# Devices and drivers

Renga can run some devices with more than one driver: a native driver, a
Linux driver through LinuxKPI, or a driver ported from FreeBSD or OpenBSD.
Every device has a default driver. You can choose another one, switch a
device off, and go back to the default at any time.

## See which driver runs a device

Open **Control Panel > Hardware > Devices and drivers**. Each row shows:

- a light: green when a driver runs the device; yellow for a fallback or a
  switch that waits for the next restart; grey when the device is switched
  off or not managed; red when the device should have a driver and has none;
- the device and its PCI location (for example `0000:03:00.0`);
- the driver and its kind, for example `mt7921e (LinuxKPI 0.5)` or
  `edu_native (Native)`;
- why that driver runs: *Default driver*, *Chosen by you*, *Fallback* (the
  chosen driver is not installed) or *Disabled*.

The list shows the devices with a driver, a choice or a problem. Select
**Show all devices** to see the rest.

In Terminal, `drivers list` shows the same, and `ifconfig` names the driver
of each network interface (`Driver: ...`).

USB devices appear in `drivers list` with their port, for example
`usb 3.5` (the controller, then the ports from it). The page does not list
USB devices yet, and choosing a driver for a USB device is not offered in
the page or the `drivers` command yet.

## Choose another driver

1. Select the device and click **Change driver...** (or double-click it).
2. Pick a driver. The default is marked *(recommended)*; each driver shows
   its kind, its test status and a short note.
3. Click **Use this driver**.

The switch happens right away when the current driver can stop. Renga then
checks that the new driver took the device; if it did not, the previous
driver is put back and the sheet says why. When the device is in use (a disk
you are working on, for example), you are asked whether to switch at the
next restart instead.

**Disable this device** stops every driver for the device. **Reset to
default** gives it back to its default driver.

In Terminal:

    drivers use 0000:03:00.0 mwx
    drivers disable 0000:03:00.0
    drivers reset 0000:03:00.0

## History

Select **Show the history of changes** on the page, or run `drivers history`.
Every change is listed with its time and reason, including the changes Renga
made on its own (below).

## When something goes wrong

Renga protects you from a driver that does not work:

- **A chosen driver that does not start, or is no longer installed:** the
  device gets its default driver again, and the history says so.
- **A start that does not reach the desktop:** a switch made for the next
  restart is undone at the following start. After two such starts in a row,
  the boot menu opens with recovery choices, and the drivers you chose are
  not used for that start; the menu says so.
- **A driver that crashes the system twice within seven days:** it is
  switched off for that device (*Disabled: <driver> crashed twice*), and a
  notification says so after you log in. Click it, or use **Change
  driver...** on the page: **Try again** gives the device back to that
  driver, or pick another one.

You can also start without your choices yourself. Hold **Space** while
Renga starts (on PCs with a BIOS, **Shift** works too) to open the boot
menu, then choose **Select safe mode options** (shortcut **s**):

- **Default drivers** (shortcut **d**): every device gets its default
  driver for this start. Your choices are kept for the next normal start.
- **Native drivers only** (shortcut **n**): no Linux or ported driver runs
  for this start. Devices that only have such drivers have none.

Press **Escape** to go back, then **b** to continue booting.

To undo every choice at once, click **Reset all drivers...** on the page.
Every device returns to its default driver at the next restart.
