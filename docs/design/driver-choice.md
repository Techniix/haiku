# Driver choice: one policy decides which driver runs a device

Status: DESIGN, revision 3, 2026-12-15 (relay M-12, M-13, M-14). Revisions 2 and 3 answer two rounds of an
independent review (section 12). Built in batch 20; it exists before mwx(4) or any second driver for an already supported
device enters an image (M-12 said batch 19; mwx has not been imported, so the order holds).
Owner: lane K. Register entries: `F-26` (LinuxKPI), `F-28` (Control Panel), `F-51` (crash logs), `F-67`
(boot menu).

## 1. Goal

The maintainer always knows, and chooses, which driver runs each device. One policy decides it, never load
order, directory order, devfs priority or which copy of a file is newer. Choosing is simple: a device, its
active driver, "Change driver...". Underneath it can do more: per-device choices, a disabled state, a
history, and every action as a command. A wrong choice never leaves the machine without a working device
that it had before.

## 2. What exists (M-10 look-first)

These sources were checked: a code map of the tree, and `docs/design/renku-imports/network.md` section 3,
which first worked out the mwx case. The review found more (section 12).

### 2.1 Where a driver gets a device today

| Path | How the driver is chosen | Decision point |
| --- | --- | --- |
| New-style drivers (`device_manager.cpp`) | `_FindBestDriver()` takes the highest `supports_device()` score; on a tie the first module seen wins. A re-probe keeps the current child unless a candidate scores higher (`bestSupport` starts at `previous->fSupportsParent`) | `_FindBestDriver()`, under `sLock` |
| Legacy drivers that reserve (`freebsd_network`: LinuxKPI `mt7921e`, every FreeBSD/OpenBSD network driver; HDA and eight other audio drivers) | devfs loads every driver in `drivers/dev/<class>` in directory order; each walks PCI and calls `pci->reserve_device(…, name)`; the first one keeps the device | `pci_reserve_device()` |
| Legacy drivers that do not reserve (about 20 native drivers, among them every graphics driver) | Every driver that matches attaches | None |
| USB drivers (`usb` bus manager) | `Stack::NotifyDeviceChange()` (hot-plug) and `InstallNotify()` offer each device to every registered driver whose descriptor matches; nothing is exclusive | Per driver, in those two calls |
| `freebsd_network` USB drivers | Walk USB devices once in `init_hardware` (`_fbsd_init_hardware_uhub()`); no hot-plug | That walk |
| Copies of one legacy driver | The leaf name decides (`add_driver()`); a higher-priority copy takes over; Renga's `driver_override.h` lets an older non-packaged copy yield to the system copy | `add_driver()`, `get_priority()` |
| LinuxKPI `lkpictl enable|disable`, LinuxKPI Manager "At boot" | Add or remove the `drivers/dev/<publish>` link of a non-packaged driver | The file system |

### 2.2 Other facts that shape the design

- **What the loader preloads:** only `home/config/settings/kernel/drivers/*`
  (`load_driver_settings.cpp`). Those settings are readable from the kernel's first bind, before any
  volume is mounted. Package data (`data/...`) is not. `device_manager_probe()` does no file I/O under
  `sLock`, on purpose.
- **What the kernel can switch:**
  - A legacy driver unloads only when it has no open device and publishes nothing
    (`UninitDevice()`, `unload_driver()`). Unloading drops all of that driver's devices at once.
  - New-style replacement goes through `_Probe()`. Until the old node dies, the new child waits
    (`NODE_FLAG_WAITING_FOR_DRIVER`, `B_BUSY`), so an old node that is still open blocks it.
  - No userland API unbinds anything.
- **Where the driver is already recorded:** a PCI reservation node carries a `legacy_driver` attribute
  (`pci.cpp`), readable through the existing `DM_GET_NEXT_ATTRIBUTE`.
- **The Control Panel's "Devices and drivers" page already exists** (`DriversPage` in
  `ControlPanel.cpp`). It lists devices and LinuxKPI drivers, and shows "Native or none" for native
  drivers because it cannot tell which one bound a device.
- **Crash reports:** `crash_report.cpp` already records the legacy driver and operation that were
  running at panic time, and the loaded images. crash_collector reads them at the next boot (`F-51`).
  The loader counts boots that do not finish.
- **The boot menu's "Native drivers only"** and a last-boot driver list are already planned in
  `docs/design/graphical-boot-menu.md` (`F-67`). This design provides the option; that plan places it.
- **The `get_priority()` prefix bug** (`/boot/system` matches `/boot/system/non-packaged`) is Renku
  import #985 (`docs/design/renku-imports/kernel.md`). It is taken from there, with its tests
  (`driver_override_test`, `wlan_reload`).
- **net_server** keeps interface settings by device path. A switch from `/dev/net/rtl81xx/0` to
  `/dev/net/rtl8139/0` loses them unless they are carried over.

### 2.3 Prior art (M-6)

- **Linux:** `driver_override` and `bind`/`unbind` in sysfs: one named driver per device. This is the
  model for a chosen driver.
- **FreeBSD:** `devctl set driver [-f]` detaches the old driver and attaches the named one. This is the
  model for switching. `hint.<driver>.<unit>.disabled` is the model for disabling.
- **NetBSD:** `userconf` disables a driver at boot.

None of these has the three states, verify-and-revert or the single history, so those are Renga's own,
built on Haiku's driver_settings format. No code is imported. The parser is new and MIT.

## 3. The model

### 3.1 Device identity

| Bus | Identity | Location (only for identical devices) |
| --- | --- | --- |
| PCI | `pci <vendor> <device> [<subvendor> <subdevice>]` | `at <domain>:<bus>:<dev>.<fn>` |
| USB | `usb <vendor> <product> [interface <n>]` | `at <port path>` (hub ports from the root, e.g. `1.2.4`, computed by walking the `Hub` parents) |

- **USB interfaces:** a USB rule may name an interface, so a composite device (audio plus HID) keeps
  one driver per interface. The USB stack passes the interface a driver matched through (its
  support descriptor's class matched that interface); a driver that matched the device as a whole
  (by its IDs or device class) has no interface, and only rules without an interface apply to it.
- **USB port paths:** the first number is the bus (the host controller's place in the USB stack,
  from 1), then the hub ports from the root hub, each from 1. A device keeps the path it had when
  it was added, so its removal is reported under the same path. The path is that of the physical
  port: the same device in another port is another location.
- **Drivers that take every USB device** (registered without support descriptors, such as
  `usb_raw`, which libusb uses) do not run the device and are outside the policy.
- **Matching order:** the most specific rule wins. First a rule with location and subsystem or
  interface, then with location only, then IDs only.

### 3.2 Drivers: the name the kernel sees, and what each driver declares

- **The driver's name** is the name the kernel already uses at the decision point:
  - legacy drivers: the binary's leaf name (`mt7921e`, `mediatekwifi`, `hda`), which is also the name
    passed to `reserve_device()`;
  - new-style drivers: the module name;
  - USB drivers: the name given to `register_driver()`.

  Tools show that name; manifests may give a display name besides it.
- **What a driver declares about itself** comes from the driver binary, so the kernel can read it
  before any volume is mounted and no data file can claim to be the default:

  ```
  // headers/private/kernel/driver_choice.h (new, add-only)
  typedef struct {
      uint32      version;        // 1
      const char* kind;           // "native", "linuxkpi" or "ported"
      const char* driver_version; // "0.5-stage-e", "1.49-renku470"
      bool        alternative;    // claims nothing unless chosen
  } driver_choice_info;
  // A legacy driver or a new-style module's image exports `driver_choice_info driver_choice;`.
  // (No field is added to driver_module_info: old modules would be read past their end.)
  ```

  A driver without it is `native`, its version is the system version, and it is a default.
  `freebsd_network`'s glue macros and LinuxKPI's glue fill it in. For mwx, Renku's glue gets
  `alternative = true` (network.md's `HAIKU_DRIVER_ALTERNATIVE`).
- **How the kernel finds the declaration:**
  - Legacy drivers: at `pci_reserve_device()`, the kernel looks the caller's name up in devfs's driver
    table and reads the symbol with `get_image_symbol()`. This is re-entrant under devfs's recursive lock.
  - New-style drivers: the module's image is read the same way.
- **Manifests are for people and tools only.** The kernel never reads them. They keep LinuxKPI's
  existing format (`device 14c3 7961 "MT7921"` lines, which `Catalog.cpp` already parses) and gain the
  optional fields `kind`, `note`, `test_status` and `verify`.
  - Locations: LinuxKPI's stay in `data/linuxkpi/drivers/`; other drivers' manifests go in
    `data/drivers/`. Catalog reads both, in the order it uses now.
  - The build checks that each manifest's `name` is the binary's name.

### 3.3 The policy file: one source of truth

`~/config/settings/kernel/drivers/driver_policy`
- **Format:** driver_settings, human-readable, versioned.
- **Location:** the directory the loader preloads, so it applies from the first bind.
- **Scope:** machine-wide, as every file in that directory already is.

```
version 1
device pci 14c3 7922 {
	state  chosen
	driver mediatekwifi
	since  "2026-12-15T10:02:11Z"
}
device pci 10ec 8139 at 0000:00:04.0 {
	state  chosen
	driver rtl8139
	copy   non-packaged        # only when a non-system copy is chosen
	since  "2026-12-15T10:04:00Z"
}
device usb 0bda 8179 {
	state  disabled
	since  "2026-12-15T10:05:00Z"
	reason "crashed twice"     # set when the system disabled it
}
```

A device has exactly one of three states, and nothing else is stored:
- **Default:** no entry. The best non-alternative driver runs it (section 4.1).
- **Chosen:** the named driver runs it, and optionally a named copy of it.
- **Disabled:** no driver that goes through a decision point runs it.

Reset rules:
- "Reset to default" removes the device's entry; "Reset all" empties the file.
- When a chosen driver is removed or no longer loads, its entry is removed, so the device goes back to
  Default (M-13 item 5). The removal is logged and notified. Reinstalling the driver does not quietly
  reactivate it.

Writes are atomic: a temporary file in `/boot/system/var/driver_policy/` (outside the preloaded
directory), then a rename. The tools keep the previous file as `driver_policy.previous`, beside it in the
preloaded directory, so the kernel can fall back to it (section 4.5). A file that does not parse is ignored as a whole (Default everywhere), with a
syslog line and a warning on the page; it is never half-applied.

### 3.4 Copies of one driver are a policy value

A non-packaged or user copy of a driver never wins by its location or its date. Devfs keeps one copy
of a legacy driver per name, chosen before any device is known, so the copy is a **per-driver**
setting, not a device state:

```
driver mt7921e {
	copy non-packaged
}
```

`add_driver()` and the kernel daemon's add and remove events (`handle_driver_events`, which swap
copies today by `get_priority()`) load the system copy unless the policy names another copy. If no system
copy exists, the copy that is installed is used, so a copy installed at run time no longer wins through
`binary_updated`. This ends the hidden "non-packaged mt7921e overrides the packaged one" rule (M-12 1a).

Developers install a test build with `drivers copy mt7921e non-packaged`, or with
LinuxKPI Manager's "Use this build". Either way the choice is a visible entry.

`driver_override.h`'s version check stays as a guard: a chosen non-system copy that is older than the
system copy gives a warning on the page.

### 3.5 Why a driver runs a device

Every binding has a reason, and the tools show it:
- `default`
- `chosen by you on <date>`
- `fallback: <driver> is not installed`, `fallback: <driver> failed to start` or `fallback: the default
  driver is not installed`
- `disabled by you on <date>`, or `disabled: <driver> crashed twice (<date>)` with "Try again"
- `safe mode: native drivers only`, or `safe mode: default drivers`
- for devices whose drivers bypass the decision points: `not managed (<driver> does not reserve the
  device)`

## 4. How it works

### 4.1 The decision

`driver_policy` is a kernel component in `src/system/kernel/device_manager/` (a protected path).

**Loading.**
- `device_manager_init()` loads the preloaded `driver_policy` once, while only preloaded data is in use
  (`gKernelStartup`). It keeps the handle for the whole uptime, so the first binds parse memory and never
  re-open a file under `sLock`.
- A reload, after a tool changes the file, happens through the generic syscall: the file is loaded
  outside `sLock`, and the new copy is swapped in under a short lock.

**The question it answers:**

```
bool driver_policy_allows(const char* driver, const device_identity& id, policy_reason* reason);
```

**Rules, in order.** The kernel decides only from the policy and the asking driver's own declaration. It
keeps no table of installed drivers, because legacy drivers load lazily, one class at a time.
1. **Disabled device:** no driver is allowed.
2. **Chosen device:** only the chosen driver is allowed, if it is installed.
   - Legacy drivers: a `stat()` of `bin/<name>` in the driver directories. Legacy loading runs after
     the mount and outside `sLock`, and the result is cached per boot.
   - New-style drivers: the chosen module is among the candidates `_FindBestDriver()` already walks.

   A chosen driver that is not installed counts as Default (rule 3).
3. **Default:** any driver that is not an alternative. Where shipped drivers overlap, the defaults table
   decides (below).

**What the kernel does not do.**
- An alternative claims nothing unless it is chosen, even when the default driver is missing.
- A chosen driver that fails to attach is not replaced in the kernel.

Both cases are repaired in userland (section 5): `driver_policy_settle` finds a device with no driver
and an installed candidate, then writes the entry or removes it and re-triggers the class. The kernel
does not guess at load order.

**The defaults table.** Where several shipped non-alternative drivers claim one ID, the result must not
depend on load order. QEMU's 8139C+ is an example: FreeBSD `re` (rtl81xx) and `rl` (rtl8139) both list
10ec:8139 and decide by revision at probe time.
- **At build time:** a check compares the ID tables of the drivers in the image, taken from their device
  tables, not from manifests. Every ID that more than one default claims must have a line in the
  in-tree table `data/drivers/defaults`, or the build fails.
- **At run time:** the table is read at the first legacy decision, which comes after the mount. For a
  listed ID, only the listed driver is a default. New-style ties at an equal score use the same table;
  otherwise they keep the score.

**One driver per device, across both mechanisms.**
- A reservation fails while a new-style driver child holds the PCI node.
- `_FindBestDriver()` registers nothing while an allowed legacy reservation holds the node.

Today `register_node()`'s duplicate check compares only identical attributes, so it misses these cases.

### 4.2 The decision points

1. **`pci_reserve_device()`:** a reservation the policy does not allow fails with `B_NOT_ALLOWED`.
   Every reserving legacy driver already skips a device it cannot reserve. The refusal is logged once
   per driver and device, with its reason (not on every devfs probe). A driver whose `init_hardware`
   finds nothing fails to load and is unloaded, as today.
2. **`_FindBestDriver()`:** a module the policy does not allow is skipped before `supports_device()`.
   If `previous` (the current child) is no longer allowed, `bestSupport` starts at 0, so an allowed
   driver can replace it at a re-probe. If nothing wins (the device is Disabled), `previous` is
   unregistered. This applies only to nodes with PCI IDs.
3. **USB: `Stack::NotifyDeviceChange()` and `InstallNotify()`:** a driver the policy does not allow is
   not offered the device or interface. The check is in `Device::ReportDevice()`, which both call:
   a refused driver gets `B_NOT_ALLOWED`, so the stack does not rescan (load) it for that device.
   Removal releases the binding.
4. **`freebsd_network`'s `_fbsd_init_hardware_uhub()`:** the same check, through the kernel's
   `driver_policy_check_usb_id()`. The USB bus manager registers a describer with the kernel while it
   is loaded (`driver_policy_set_usb_describer()`), which gives a USB id's IDs and port path; the USB
   module's public interface is unchanged.
5. **`add_driver()`:** the copy rule from section 3.4.

### 4.3 What stays outside

These are outside, and the page says so:
- **Native legacy drivers that do not reserve:** about 20, among them every graphics driver. They show
  as `not managed` and cannot be chosen or disabled. A device joins driver choice when its drivers
  reserve. That change is made when a second driver for such a device appears, and Renga's driver
  checklist (PORTING.md) requires it of new drivers.
- **Graphics:** Quasar against the generic framebuffer (M-13 item 8) depends on the GPU stack's
  presentation path. `vesa` and the framebuffer are not PCI drivers, and app_server chooses the
  accelerant. Graphics choice is designed in `docs/design/gpu-stack.md` as a follow-up decision, with
  this policy as its store and the same page. It is not built in this batch, and M-13 item 8 stays "partly" for graphics until `gpu-stack.md`
has that section.
- **Boot storage:** the controller of the boot volume follows the policy from the first bind, because
  the policy is preloaded. It cannot be switched live; a switch there always happens at the next
  restart (section 4.5).

### 4.4 The attach line and the list

Logging:
- At each allowed reservation, at each new-style registration, and when a USB `device_added` returns
  B_OK, one line is written:

  ```
  driver_policy: pci 0000:03:00.0 [14c3:7922]: mt7921e (LinuxKPI 0.5-stage-e), default
  ```

- A matching `released` line is written at unreserve.

The kernel keeps these bindings. The generic syscall `list` returns them with their reasons. That is how
the page and `drivers list` know which native driver runs a device, and the page no longer has to say
"Native or none".

The generic syscall (`register_generic_syscall`, subsystem `driver_policy`) is add-only and leaves the
syscall table unchanged. It offers:
- `list`
- `reload`
- `unbind <driver> [<device>]`
- `reprobe <device>`

Calls from teams with a foreign personality (Renguin) are refused. Native teams all run as uid 0, so for
them the check adds nothing; switching is guarded by the tools, not by permissions. This is said plainly
because it is not a security boundary.

### 4.5 Switching: change, verify, keep or revert

`libdriverchoice` does the switching; the `drivers` command and the page both use it.
1. **Decide whether it can be done live, before changing anything:**
   - A legacy driver is unloaded as a whole: the switch is live only if every device the old driver runs
     can be closed. For network devices, net_server takes the interface down and closes it. If the old
     driver also runs another device that is open (two identical cards, the boot disk), the switch is
     "at next restart".
   - A new-style switch is live only if the old node is not open. Otherwise it is "at next restart".
   - The tool says which it will be before the user confirms.
2. **Live:** write the new policy, keep `driver_policy.previous`, and write the marker
   `driver_policy.switching` (device, old, new, deadline). Then `reload`, `unbind` the old driver,
   `reprobe` the device, and verify.
3. **Verify** within a time limit, 20 s by default; a manifest may set its own. The check is the
   manifest's `verify` class:
   - `net`: an interface appears and goes up. For Wi-Fi a scan returns, or the link returns if it was up.
   - `audio`: a Media node appears.
   - `storage`: the disk is published.
   - `input`: a device node appears.
   - `published`: a device appears under the driver's class directory. This is the default.
4. **On success:** remove the marker, add a history line, and copy net_server's settings for the old
   device path to the new one (address, DNS, Wi-Fi network) before the interface comes up.
5. **On failure:** restore `driver_policy.previous`, `reload`, unbind the new driver, reprobe, and check
   the old driver the same way. Then remove the marker and record a history line with the reason. If the
   old driver does not come back either, the result is "Default" with a red light and "Restart to
   recover" (a restart binds the defaults).
6. **At next restart:** write the new policy, plus the marker with `at_boot`. At boot,
   `driver_policy_settle` (a launch_daemon job) verifies the device. On failure it restores the previous
   file and asks for one more restart. The page says so before the switch.

The marker (`driver_policy.switching`, in the preloaded directory) is not a policy state: it is how an
interrupted switch is found. Recovery cannot wait for userland, because a new driver that panics at attach
would panic on every boot:
- **The boot loader** hands the kernel its count of starts since the last one that reached the desktop
  (`loader_state`'s boot counting, the preloaded settings file `driver_policy_boot`, `failed_starts`).
- **In the kernel:** `driver_policy` reads the marker at load. For a live switch, if the deadline has
  passed, it applies `driver_policy.previous` instead of the policy for this boot. For an "at next
  restart" switch (`at_boot true`) it does so when the start after the switch did not reach the desktop
  (`failed_starts` 1 or more). After two failed starts in a row it runs the default drivers, as the
  safe-mode option "Default drivers" does (the state reports it). `driver_policy_settle` then makes a
  restore permanent, removes the marker and records it. Not yet: the boot menu saying so.

**A device opened mid-switch:** if the device is opened between the "not open" check and the reprobe, the
new child waits behind an obsolete one. The revert does not reprobe on top of such a pair. It reports
"Restart to recover", and the marker brings the previous policy back at that restart.

### 4.6 Commands

`drivers` (new, in `src/bin`):

```
drivers list [--all] [--json]          devices, active driver, kind, version, reason
drivers show <device>                  candidates (kind, version, test status, note), history
drivers use <device> <driver> [--copy non-packaged|user] [--at-boot] [--timeout N]
drivers disable <device>               drivers enable <device>
drivers reset <device> | --all
drivers copy <driver> system|non-packaged|user
drivers history [<device>]
```

A device may be given as an identity, a PCI location, a `/dev` path or an interface name (`/dev/net/
mt7921e/0`). The `list` bindings map each of these to a device.

Changes to existing tools:
- `lkpictl enable|disable` and LinuxKPI Manager's "At boot" stop touching `dev/` links. They write the
  policy through `libdriverchoice` (M-13 item 1: one source of truth).
  - `disable <driver>` means "do not use this driver". For each device it runs, it writes Chosen
    (the device's other candidate, which the tool names: `lkpictl disable <driver> --use <other>`)
    when there is one. Otherwise it writes Disabled, and the tool says the device will have no driver.
    Each entry's reason is "do not use <driver>", plus "; was <state> <driver>" when it replaced an
    entry. The switch is live where the driver can stop.
  - `enable <driver>` undoes `disable`: it puts back the entry `disable` replaced, or removes the entry
    when there was none (the device then runs its default). A disabled device gets the driver back at
    once, one chosen for another driver at the next restart. For a non-packaged driver whose `dev/` link
    is missing, `enable` also restores the link: that is installation, not a choice.
    `lkpictl drivers` gains an ACTIVE FOR column. LinuxKPI Manager's button reads "Do not use" and
    "Use again".
- `ifconfig` prints `driver: <name> (<kind> <version>)` from `list`.

### 4.7 History

`/boot/system/var/log/drivers.log` is append-only and rotated at 1 MiB, keeping one older copy. It has one
line per change, fallback, reset, strike or revert, with the time, the device, the old and new driver,
the reason and the result. The tools write user changes. `driver_policy_settle` writes what happened at
boot: kernel fallbacks taken from the `list` reasons, reverts and strikes. Renga Doctor includes the
policy file, the last 50 history lines and `drivers list`.

## 5. Self-healing

- **A chosen driver that is removed or no longer loads:** the entry is removed, the device runs its
  default, and a notification and a history line follow (section 3.3).
- **The default driver is missing:** `driver_policy_settle` finds the device without a driver. If the
  manifests name an installed alternative for it, it writes a Chosen entry, with the reason
  `fallback: the default driver is not installed`, and re-triggers the class.
- **A chosen driver fails to attach at boot:** `driver_policy_settle` removes the entry, re-triggers the
  class so the default binds, and notifies.
- **A driver that crashes:**
  - At the next boot, crash_collector reads the crash report. It names the driver that was running in
    its init or uninit hook. For a panic elsewhere, the faulting image is used when it is a driver.
  - A driver that crashed while it ran a managed device gets a strike for that device. Strikes are kept
    in `/boot/system/var/driver_policy/strikes`.
  - Two strikes within seven days disable the driver for that device: a Disabled entry with the reason
    `<driver> crashed twice`, a notification, and "Try again" on the page. When the device has another
    candidate, the notice offers it.
  - This applies to every driver, defaults included (`F-26` asks for crashing Linux drivers to be
    disabled).
  - Hangs are covered by the loader's boot counting.
  - The kernel writes no file for this. crash_collector runs `drivers strike <report>` for each kernel
    report it saves; a report is counted once, and debugger entries on purpose (user request, keyboard,
    debugger) are not crashes. After login, crash_report_notifier shows one notification per
    switched-off device (click: the page); its "Change driver..." preselects the driver and says
    "Try again".
- **An interrupted switch:** restored at boot from the marker (section 4.5).
- **Safe mode:** "Default drivers" (ignore the policy file) and "Native drivers only" (allow only
  `kind native`). Each is a `/safemode/` option read by `driver_policy`. Both are in the boot menu's
  safe mode options (shortcut `s`, then `d` or `n`). After two failed starts the recovery menu says
  when the chosen drivers are not used.
- **Firmware:** firmware belongs to its driver's package, and the manifest names its directory.
  `drivers show` reports missing firmware.

## 6. The page: extend "Devices and drivers" (Control Panel, `F-28`)

The existing `DriversPage` keeps its place and list. Changes:
- **Each row:**
  - a status light: green running, yellow fallback or switching, grey disabled or not managed, red no
    driver;
  - the device;
  - the active driver with its kind label ("LinuxKPI 0.5", "Native", "Ported 1.49");
  - the reason, in small type.

  By default the list shows devices with a candidate, a choice or a problem. "Show all devices" shows the
  rest.
- **"Change driver...":** a sheet with one radio choice per candidate. Each choice shows the kind,
  version, test status and the manifest's one-line note, with the default marked "(recommended)".
  - Buttons: "Use this driver", "Disable this device" and "Reset to default".
  - If the switch would be "at next restart", the sheet says so before the click.
  - During the switch: "Starting mwx... checking Wi-Fi...". Then "Now using mwx", or "mwx did not
    work (no scan result in 20 s); back to mt7921e" with "Show details".
- **Advanced** (collapsed):
  - the driver's settings (LinuxKPI tunables link to LinuxKPI Manager);
  - its log lines;
  - the history;
  - the copy choice ("Use the non-packaged build");
  - location rules for identical devices;
  - "Reset all drivers".
- **Elsewhere:**
  - Network preferences shows "Driver: mt7921e (LinuxKPI 0.5)" with a link to the page. `ifconfig`
    prints the same line per interface ("Driver: <driver> (<kind> <version>), <why>, PCI <location>").
  - LinuxKPI Manager links its devices to the page.

The page follows the Control Panel's layout and large-font rules and gets the `largefont` gate.

## 7. Tests (QEMU, harness suite `driver_choice`)

### 7.1 Candidate pairs on QEMU devices

| Pair | Device | Kinds | Covers |
| --- | --- | --- | --- |
| `lkpi_pcitest` (default) and `edu_native` (new test driver, alternative) | `edu` 1234:11e8 | legacy, both reserve | decision point 1, switching a legacy driver, failure modes |
| `nvme_disk` (new-style, real) on two extra QEMU NVMe controllers at slots 1c and 1d | `nvme` 1b36:0010 | new-style | decision point 2: a disabled device; a chosen module that is not installed (the second look runs the default). Replaced the planned `edu_dm`: `edu`'s class (0xff) is never probed for new-style drivers. Replacement at re-probe and the "open, so at next restart" path move to piece 2 |
| `rtl81xx` and `rtl8139` (FreeBSD `re` and `rl`) | QEMU `rtl8139` NIC (8139C+) | real network drivers | `net` verification, net_server close and settings carry-over, including a static IP address. Piece 1 first confirms which of the two attaches today; `rl` declines the C+ at probe time, so the pair may need `rl`'s probe to accept it when chosen |
| `usb_ccidtest` (default, by IDs) and `usb_ccidtest_alt` (alternative, by interface class 0x0b) | QEMU `usb-ccid` reader (08e6:4433), hot-plugged into port 1 of its own xHCI controller (slot 1b) with `device_add` and `device_del` (`CE-HOST usb_ccid add|remove`) | USB | decision point 3, hot-plug, port paths, interface rules. Decision point 4 has no QEMU pair: no FreeBSD USB driver matches a QEMU device |

### 7.2 Cases

- **Binding:** both drivers installed, exactly one binds, the expected attach line, and `list` names it.
- **Switching:** a live switch; a switch that fails because attach fails; one that fails because attach
  works but verification does not (a mode where `edu_native` publishes nothing); a revert where the old
  driver fails to rebind (a "Restart to recover" result); and "at next restart" with the boot-time
  verify.
- **Install, remove and update:**
  - install, remove and update of each test driver, the update through the `binary_updated` reload path;
  - removing a chosen driver (fallback, notice, entry removed);
  - removing the default (an alternative runs the device).
- **Persistence and state:** reboot persistence; `disable`, `enable`, `reset` and `reset --all`; a
  policy file that does not parse.
- **Two identical devices:** two `edu` devices with location rules; a switch of one while the other is
  open must say "at next restart".
- **Crash recovery:** a mode of `edu_native` that panics at attach. After two boots it is disabled, with
  "Try again" (multi-boot harness mode). A switch interrupted by a forced reset is restored at the next
  boot.
- **Safe mode:** both options.
- **Copies:** copy choice with a non-packaged `edu_native`, so a non-packaged copy does not win without an
  entry.
- **Build checks:** two defaults for one ID without a `defaults` line fail the build.
- **Mechanisms:** one mechanism per device: a legacy reservation and a new-style node never both hold a
  device (piece 1c; the test pair is still to be found, since `edu` cannot carry a new-style driver).
- **Kernel recovery:** a driver that panics at attach after an "at next restart" switch; the next boot
  applies `driver_policy.previous`. Two failed boots set "Default drivers".
- **Parser:** a userland test of the header-only parser (precedence, locations, interfaces, malformed
  files).
- **Page:** `driver_choice_ui` takes screenshots of the list and the sheet, and runs `largefont`.
- **Hardware list (`WIFI-HARDWARE-TEST.md`):** switch the MT7922 between mt7921e and mwx and back, once
  mwx is imported. Every hardware Wi-Fi result names the active driver from `drivers list`.

## 8. Driver authors (PORTING.md section)

A driver joins driver choice in four steps:
1. Declare `driver_choice_info` (glue macros do it for FreeBSD, OpenBSD and LinuxKPI drivers).
2. A legacy PCI driver reserves its devices with `pci->reserve_device()` before touching them.
3. Ship a manifest whose `name` is the binary's name.
4. Publish under the class directory the manifest names.

New-style and USB drivers need only steps 1 and 3.

## 9. Images and documentation

- **build.txt:** `build.txt` names the default driver per device class that has candidates, with how
  to check (`drivers list`) and switch (`drivers use`). Hardware test reports name the active driver.
- **User page:** `docs/user/drivers.md`, also in Help, covers seeing and changing drivers and recovering
  with safe mode, "Reset all" and `drivers reset`.
- **PORTING.md:** the section from section 8.

## 10. Pieces (batch 20)

1. **Kernel:**
   - `driver_policy`, with its loading, rules and the `installed` table;
   - decision points 1, 2 and 5, with the attach and released lines;
   - the generic syscall and the safe-mode options;
   - `driver_choice_info` and the glue changes;
   - the `get_priority()` fix from Renku #985;
   - the test driver `edu_native`, and `nvme_disk` on two extra NVMe controllers.

   Tests: parser, binding, copies and safe mode. A default-profile boot run.
2. **Switching and recovery:** `libdriverchoice`, the `drivers` command, live and at-restart switching,
   verification, revert, the marker, history, net_server settings carry-over, `driver_policy_settle`,
   and crash strikes through crash_collector. `lkpictl` and LinuxKPI Manager write the policy. Tests:
   switching, install and remove, crash, identical devices, the rtl pair.
3. **Page and integration:** the `DriversPage` changes, the safe-mode menu items, Network preferences,
   `ifconfig`, Renga Doctor, `build.txt`, the user page, PORTING.md and manifests. Tests:
   `driver_choice_ui` and `largefont`. Screenshots go to the relay as a status line (M-14).
4. **USB:** decision points 3 and 4, interface rules, port paths, and the hot-plug test.
   Done: `driver_policy_check_usb()` and `driver_policy_check_usb_id()` in the kernel, the check in
   `Device::ReportDevice()`, the describer, the FreeBSD walk, `drivers list` rows `usb <path>`.
   USB devices are not on the Devices and drivers page yet (it lists PCI devices).

mwx(4) is imported after pieces 1-3, as an optional package with `alternative = true`.

## 11. Decisions this design makes (the maintainer may change them, M-14)

- **The policy file sits in the loader-preloaded settings directory** (machine-wide, like every file
  there), so it applies to the boot controller too.
- **Copies are a per-driver policy value;** non-system copies never win without an entry. This changes
  the developer workflow: a test build is selected with `drivers copy <driver> non-packaged`.
- **Graphics is outside this batch,** designed with the GPU stack. Native drivers that do not reserve
  are "not managed" until a second driver appears for their devices.
- **Crash strikes count crashes in any driver,** two within seven days.
- **The verification time limit is 20 s** by default.

## 12. Review (2026-12-15)

An independent review of revision 1 found five blocking problems. Revision 2 answers each one.

**Blocking:**
- **B1, the policy is unreadable early:** answered by section 3.3 (the loader-preloaded directory) and
  section 4.1 (loading without file I/O under `sLock`).
- **B2, the `_Probe()` replacement path:** answered by section 4.2 (`bestSupport` reset when `previous`
  is no longer allowed) and section 4.5 (live only when the old node is not open).
- **B3, legacy unload is per driver:** answered by section 4.5 (a switch is "at next restart" when the
  driver runs another open device).
- **B4, copies decided by a hidden rule:** answered by section 3.4.
- **B5, `lkpictl` and the Manager as a second decider:** answered by section 4.6.

**Should fix:**
- **S1:** the manifest format kept, and manifests are no longer trusted by the kernel (section 3.2).
- **S2:** names (section 3.2).
- **S3:** USB decision points and interfaces (sections 3.1 and 4.2).
- **S4:** drivers without a manifest and graphics (sections 3.2 and 4.3).
- **S5:** exactly three states (section 3.3).
- **S6:** the default missing (section 4.1).
- **S7:** two defaults (section 4.1).
- **S8:** crash strikes through crash_collector (section 5).
- **S9:** net_server and the attach line (sections 4.4 and 4.5).
- **S10:** permissions said plainly (section 4.4).
- **S11:** who writes the history (section 4.7).

**Minor:**
- `usb_scsi` dropped from the reserving drivers.
- #985 cited.
- Port paths defined.
- Refusal logged once.
- The existing page, the `legacy_driver` attribute and the boot-menu plan are used.
- The test plan gaps are covered in section 7.

### Round 2 (revision 2 re-checked)

The re-check found two new blocking problems in revision 2 and gaps in three of its answers. Revision 3
answers them:
- **N1, the installed-drivers table:** the kernel decides from the policy and the driver's own
  declaration only. Installed means a `stat()` for legacy drivers and the candidate list for new-style
  ones. The fallbacks are repaired by `driver_policy_settle` (sections 4.1 and 5).
- **N2, a boot loop after a bad switch:** the kernel applies `driver_policy.previous` itself, and the
  loader sets "Default drivers" after two failed boots (section 4.5).
- **B1:** the policy is loaded once at `device_manager_init()` and its handle kept.
- **B2:** a Disabled device unregisters `previous`; an obsolete and waiting pair is not reprobed; one
  mechanism per device.
- **B4:** copies are per driver and also govern the kernel daemon's events.
- **B5:** what `lkpictl disable` writes.
- **S7, two defaults:** the build-checked defaults table.
- **Smaller points:**
  - the declaration is an exported symbol, not a new field in `driver_module_info`;
  - the temporary file lives outside the preloaded directory;
  - a static-IP test;
  - graphics stays "partly" for M-13 item 8 until `gpu-stack.md` has its section.
