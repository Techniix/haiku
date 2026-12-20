#!/usr/bin/env python3
#
# Copyright 2026, Renga contributors.
# Distributed under the terms of the MIT License.
#
"""Self-test for ce-test.py's result analysis.

A harness that silently passes broken output is worse than none, so this
feeds the audio and serial analysis known-good and known-bad input and
checks the verdicts. Runs on the host in a few seconds:

    3rdparty/ce/harness/selftest.py
"""

import importlib.util
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import argparse
import tempfile
import types
import atexit


# Every temporary file and directory of this run (about a hundred
# tempfile.mkdtemp() calls in the checks below, and whatever ce-test.py or a
# child process makes) goes into one directory, removed when the run ends,
# however it ends short of a kill. Before, the checks' directories stayed in
# /tmp after every run (infra/harness-hygiene).
SESSION_TMP = tempfile.mkdtemp(prefix="ce-selftest.")
tempfile.tempdir = SESSION_TMP
os.environ["TMPDIR"] = SESSION_TMP
atexit.register(shutil.rmtree, SESSION_TMP, True)


HERE = os.path.dirname(os.path.abspath(__file__))


def load_harness(path):
	spec = importlib.util.spec_from_file_location("ce_test", path)
	module = importlib.util.module_from_spec(spec)
	spec.loader.exec_module(module)
	return module


def rss_child(harness_path, directory):
	"""Run as "selftest.py --rss-child <ce-test.py> <dir>": analyses the
	long recordings in <dir> with that ce-test.py and prints the peak
	resident memory in MB (see the harness memory case below). A separate
	process, so that the peak is this analysis' alone."""
	import resource
	harness = load_harness(harness_path)
	report = {}
	harness.analyze_media_audio(directory, report)
	harness.analyze_sound_audio(directory, report)
	print("peak_rss_mb %.1f" % (resource.getrusage(resource.RUSAGE_SELF)
		.ru_maxrss / 1024.0))


if len(sys.argv) == 4 and sys.argv[1] == "--rss-child":
	rss_child(sys.argv[2], sys.argv[3])
	sys.exit(0)

ce_test = load_harness(os.path.join(HERE, "ce-test.py"))

RATE = 48000
failures = 0


def write_wav(path, frames, finalize=True):
	"""frames: list of (left, right) int16 tuples."""
	payload = b"".join(struct.pack("<hh", l, r) for l, r in frames)
	size = len(payload) if finalize else 0	# QEMU killed: sizes stay 0
	header = b"RIFF" + struct.pack("<I", 36 + size if finalize else 0) \
		+ b"WAVE" + b"fmt " + struct.pack("<IHHIIHH", 16, 1, 2, RATE,
			RATE * 4, 4, 16) + b"data" + struct.pack("<I", size)
	with open(path, "wb") as wavFile:
		wavFile.write(header + payload)


def tone(left, right, seconds, rate=RATE):
	count = int(seconds * rate)
	return [(int(12000 * math.sin(2 * math.pi * left * i / rate)),
		int(12000 * math.sin(2 * math.pi * right * i / rate)))
		for i in range(count)]


def silence(seconds):
	return [(0, 0)] * int(seconds * RATE)


def analyze(frames, finalize=True):
	directory = tempfile.mkdtemp()
	write_wav(os.path.join(directory, "audio.wav"), frames, finalize)
	report = {}
	ce_test.analyze_audio(directory, report, ce_test.VIRTIO_SOUND_PHASES)
	return {c["name"]: c["pass"] for c in report["audio"]["checks"]}, report


def expect(name, condition, detail=""):
	global failures
	print("%s %s %s" % ("ok  " if condition else "FAIL", name, detail))
	if not condition:
		failures += 1


good = silence(0.5) + tone(440, 880, 3.0) + silence(0.3) \
	+ tone(660, 330, 1.5) + silence(0.3) + tone(1000, 1000, 1.5) \
	+ silence(0.5) + tone(500, 250, 1.0) + silence(0.2)
checks, report = analyze(good)
expect("clean recording passes", all(checks.values()), str(checks))

# QEMU may record nothing while the stream is stopped, so phases can be
# back to back, with arbitrary (unaligned) boundaries.
adjacent = silence(0.37) + tone(440, 880, 3.03) + tone(660, 330, 1.52) \
	+ tone(1000, 1000, 1.49) + tone(500, 250, 1.01)
checks, report = analyze(adjacent)
expect("back-to-back phases pass", all(checks.values()),
	str(report["audio"]["segments"]))

checks, _ = analyze(good, finalize=False)
expect("unfinalized WAV header is handled", all(checks.values()),
	str(checks))

# A 50 ms dropout in the middle of phase 1 must be caught.
gap = silence(0.5) + tone(440, 880, 1.5) + silence(0.05) \
	+ tone(440, 880, 1.45) + silence(0.3) + tone(660, 330, 1.5) \
	+ silence(0.3) + tone(1000, 1000, 1.5) + tone(500, 250, 1.0)
checks, report = analyze(gap)
expect("dropout in phase 1 fails", not checks["audio.phase1"],
	str(report["audio"]["segments"][:3]))
expect("other phases unaffected by dropout",
	checks["audio.phase2"] and checks["audio.phase3"], str(checks))

# Missing phase 3 (e.g. the 44.1 kHz switch broke playback).
checks, _ = analyze(silence(0.5) + tone(440, 880, 3.0) + silence(0.3)
	+ tone(660, 330, 1.5))
expect("missing phase fails", not checks["audio.phase3"], str(checks))

# Swapped channels must not be accepted.
checks, _ = analyze(tone(880, 440, 3.0))
expect("swapped channels fail", not checks["audio.phase1"], str(checks))

# Serial parsing: test lines, suite markers and a kernel panic.
directory = tempfile.mkdtemp()
with open(os.path.join(directory, "serial.log"), "w") as serial:
	serial.write("boot noise\r\n"
		"CE-SUITE virtio_sound START\n"
		"CE-TEST virtio_sound.open PASS No error\n"
		"virtio_sound: using output stream 0\n"
		"CE-TEST virtio_sound.phase1.pacing FAIL 1000 frames/s measured\n"
		"PANIC: vm_page_fault: kernel fault\n"
		"CE-SUITE virtio_sound DONE failures=1\n"
		"KERN: CE-TEST virtio_sound.open PASS echoed by syslog\n"
		"\x1b[33mvirtio_sound:\x1b[0m device stopped returning buffers\n")
report = {}
ce_test.parse_serial(directory, report)
# Two test lines (the echoed one is ignored) plus one driver error check per
# watched driver.
expect("serial: tests parsed", len(report["tests"])
	== 2 + len(ce_test.WATCHED_DRIVERS)
	and report["tests"][1]["pass"] is False, str(report["tests"]))
expect("serial: panic detected", len(report["problems"]) == 1,
	str(report["problems"]))
expect("serial: driver log kept", any("output stream" in l
	for l in report["driver_log"]))
driverCheck = [t for t in report["tests"]
	if t["name"] == "driver.virtio_sound.errors"]
expect("serial: driver error line fails the run", len(driverCheck) == 1
	and not driverCheck[0]["pass"], str(driverCheck))
otherDrivers = [t for t in report["tests"] if t["name"].startswith("driver.")
	and t["name"] != "driver.virtio_sound.errors"]
expect("serial: other drivers unaffected", all(t["pass"] for t in otherDrivers),
	str(otherDrivers))

# Guest requests: only block_resize on a scratch disk is carried out, and
# only complete lines count.
reader = ce_test.SerialReader(None, os.path.join(directory, "x.log"))
reader._host_requests(b"CE-HOST block_resize vblk0 128M\nCE-HOST block_resize ")
reader._host_requests(b"boot 1G\nCE-HOST quit\nCE-HOST block_resize vblk1 64M;quit\n")
expect("host requests: only safe ones accepted",
	[r["accepted"] for r in reader.host_requests] == [True, False, False, False],
	str(reader.host_requests))

# NVMe namespaces: a backing file with exactly the expected content passes;
# data that belongs to the other namespace, or a missing write, fails.
def nvme_check(mutate):
	directory = tempfile.mkdtemp()
	size = 8 * 1024 * 1024
	namespaces = [("nvme_ns2", 2, size, 4096, 0xb2)]
	content = bytearray(size)
	for offset, data in ce_test.nvme_expected_layout(2, size, 4096, 0xb2):
		content[offset:offset + len(data)] = data
	mutate(content)
	# Written sparse, like the guest leaves it: only blocks with data.
	with open(os.path.join(directory, "nvme_ns2.img"), "wb") as image:
		image.truncate(size)
		for offset in range(0, size, 4096):
			block = bytes(content[offset:offset + 4096])
			if block.count(0) != len(block):
				image.seek(offset)
				image.write(block)
	report = {"suites": {"nvme": ["START", "DONE failures=0"]}}
	ce_test.check_nvme_namespaces(directory, report, namespaces)
	return {c["name"]: c for c in report["host_checks"]}

checks = nvme_check(lambda content: None)
expect("nvme: exact content passes", checks["host.nvme_ns2_content"]["pass"]
	and checks["host.nvme_ns2_space_returned"]["pass"], str(checks))
def untrimmed(content):
	content[1024 * 1024:1536 * 1024] = bytes([0xb2]) * (512 * 1024)
checks = nvme_check(untrimmed)
expect("nvme: untrimmed space fails",
	not checks["host.nvme_ns2_space_returned"]["pass"], str(checks))
def cross_talk(content):
	content[1024 * 1024 + 600 * 1024] = 0xa1
checks = nvme_check(cross_talk)
expect("nvme: other namespace's data fails",
	not checks["host.nvme_ns2_content"]["pass"]
	and "1662976" in checks["host.nvme_ns2_content"]["detail"], str(checks))
def missing_tail(content):
	content[-4096:] = bytes(4096)
checks = nvme_check(missing_tail)
expect("nvme: missing write fails", not checks["host.nvme_ns2_content"]["pass"],
	str(checks))

def media_changed(kernel_line):
	directory = tempfile.mkdtemp()
	with open(os.path.join(directory, "serial.log"), "w") as serial:
		serial.write("CE-INFO /dev/disk/virtual/virtio_block/0/raw: "
			"scratch disk\r\n"
			"CE-INFO /dev/disk/virtual/virtio_block/1/raw: scratch disk\r\n"
			"CE-HOST block_resize vblk0 128M\r\n" + kernel_line +
			"CE-TEST vblk.resize_media_changed FAIL B_GET_MEDIA_STATUS -> "
			"No error (want media changed)\r\n")
	report = {}
	ce_test.parse_serial(directory, report)
	return [t for t in report["tests"]
		if t["name"] == "vblk.resize_media_changed"][0]["pass"]

expect("vblk: media change seen by the kernel's checker passes",
	media_changed("Media changed from "
		"/dev/disk/virtual/virtio_block/0/raw\r\n"))
expect("vblk: media change seen by nobody fails", not media_changed(""))
expect("vblk: media change of another disk fails", not media_changed(
	"Media changed from /dev/disk/virtual/virtio_block/1/raw\r\n"))

class TwoInstallsArgs:
	two_installs = True

def two_installs(volume_line):
	directory = tempfile.mkdtemp()
	with open(os.path.join(directory, "serial.log"), "w") as serial:
		serial.write("CE-INFO boot volume:\r\n" + volume_line)
	report = {"boot": {"volume_name": "Haiku"}}
	ce_test.check_two_installs(TwoInstallsArgs, directory, report)
	return report["host_checks"][0]["pass"]

expect("two installs: booted volume passes",
	two_installs('  Volume Name: "Haiku"\r\n'))
expect("two installs: decoy volume fails",
	not two_installs('  Volume Name: "Decoy"\r\n'))
expect("two installs: no volume reported fails", not two_installs(""))

# make_decoy() on a miniature anyboot image: an MBR with a BFS partition
# (LBA 128) and an EFI system partition (LBA 256), an El Torito boot record
# at 2 KiB sector 17, and a BFS superblock.
directory = tempfile.mkdtemp()
original = os.path.join(directory, "anyboot.img")
image = bytearray(256 * 1024)
image[446:462] = bytes([0x80, 0, 0, 0, 0xeb, 0, 0, 0]) \
	+ struct.pack("<II", 128, 64)
image[462:478] = bytes([0, 0, 0, 0, 0xef, 0, 0, 0]) \
	+ struct.pack("<II", 256, 64)
image[510:512] = b"\x55\xaa"
for sector, kind in ((16, 1), (17, 0), (18, 0xff)):
	image[sector * 2048:sector * 2048 + 6] = bytes([kind]) + b"CD001"
image[17 * 2048 + 7:17 * 2048 + 30] = b"EL TORITO SPECIFICATION"
image[128 * 512 + 512:128 * 512 + 517] = b"Haiku"
image[128 * 512 + 544:128 * 512 + 548] = b"1SFB"
with open(original, "wb") as imageFile:
	imageFile.write(image)
decoy = os.path.join(directory, "decoy.img")
made = ce_test.make_decoy(original, decoy)
with open(decoy, "rb") as decoyFile:
	copy = decoyFile.read()
expect("decoy: made", made and len(copy) == len(image))
expect("decoy: renamed", ce_test.bfs_volume_name(decoy)
	== ce_test.DECOY_VOLUME_NAME and ce_test.bfs_volume_name(original)
	== "Haiku", str(ce_test.bfs_volume_name(decoy)))
expect("decoy: BFS partition kept, EFI system partition gone",
	copy[446:462] == image[446:462] and copy[462:478] == bytes(16))
expect("decoy: El Torito boot record gone",
	copy[17 * 2048:18 * 2048] == bytes(2048)
	and copy[16 * 2048:17 * 2048] == image[16 * 2048:17 * 2048])

class MenuArgs:
	boot_menu_timeout = 0
	boot_menu_script = None

def boot_menu(seconds, lines, script=None):
	directory = tempfile.mkdtemp()
	with open(os.path.join(directory, "serial.timed.log"), "w") as serial:
		serial.write("[   0.100] Welcome to the Haiku boot loader!\r\n")
		for stamp, text in lines:
			serial.write("[%8.3f] %s\r\n" % (stamp, text))
	MenuArgs.boot_menu_timeout = seconds
	MenuArgs.boot_menu_script = script
	report = {}
	ce_test.check_boot_menu(MenuArgs, directory, report)
	return report["host_checks"][0]["pass"]

countdown = [(1.0, 'boot menu: "Continue booting" in 2 s unless a key is '
	'pressed'), (2.0, "\x1b[07;20HContinue booting in 1 s, press any key to "
	"stopboot menu: 1 s"), (2.0, 'boot menu: timeout, choosing "Continue '
	'booting"'), (3.2, "load kernel kernel_x86_64...")]
expect("boot menu: none configured, none shown passes", boot_menu(0, []))
expect("boot menu: none configured but shown fails",
	not boot_menu(0, countdown))
expect("boot menu: 2 s countdown passes", boot_menu(2, countdown))
expect("boot menu: wrong length fails", not boot_menu(3, countdown))
expect("boot menu: countdown stopped by a key fails", not boot_menu(2,
	countdown[:1] + [(1.5, "boot menu: countdown stopped by a key")]))
expect("boot menu: countdown too fast fails", not boot_menu(2,
	[(1.0, countdown[0][1]), (1.1, "boot menu: 1 s"),
		(1.2, countdown[2][1]), (1.3, "load kernel kernel_x86_64...")]))
expect("boot menu: no countdown at all fails", not boot_menu(2, []))
scripted = countdown[:1] + [(1.5, "boot menu: countdown stopped by a key"),
	(4.0, "boot menu: safe mode option driver_default_drivers"),
	(4.5, "load kernel kernel_x86_64...")]
expect("boot menu: driver_safe_mode script, option logged, passes",
	boot_menu(2, scripted, "driver_safe_mode"))
expect("boot menu: driver_safe_mode script, option missing, fails",
	not boot_menu(2, scripted[:2], "driver_safe_mode"))

class BrandingArgs:
	profile = "minimum-raw"
	output = None

def branding(welcome, volume_id=None):
	"""Runs check_branding on a serial log with the given welcome line and,
	if volume_id is given, on an ISO made with that volume ID. Returns the
	verdict of every check, by name."""
	directory = tempfile.mkdtemp()
	with open(os.path.join(directory, "serial.log"), "w") as serial:
		serial.write("[   0.100] %s\r\nload kernel kernel_x86_64...\r\n"
			% welcome)
	BrandingArgs.output = directory
	BrandingArgs.profile = "minimum-raw"
	if volume_id is not None:
		BrandingArgs.profile = "minimum-anyboot"
		content = os.path.join(directory, "content")
		os.mkdir(content)
		with open(os.path.join(content, "file"), "w") as contentFile:
			contentFile.write("x")
		subprocess.run(["xorriso", "-as", "mkisofs", "-V", volume_id, "-o",
			ce_test.image_path(BrandingArgs), content],
			stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
	report = {}
	ce_test.check_branding(BrandingArgs, directory, report)
	return {c["name"]: c["pass"] for c in report["host_checks"]}

verdicts = branding("Welcome to the Renga boot loader!")
expect("branding: Renga boot loader passes, raw image has no ISO check",
	verdicts == {"branding.boot_loader": True}, str(verdicts))
expect("branding: Haiku boot loader fails", branding(
	"Welcome to the Haiku boot loader!") == {"branding.boot_loader": False})
expect("branding: no welcome line fails",
	branding("load kernel") == {"branding.boot_loader": False})
expect("branding: renga ISO volume ID passes", branding(
	"Welcome to the Renga boot loader!", "renga-r1~beta6-x86_64")
	== {"branding.boot_loader": True, "branding.iso_volume_id": True})
expect("branding: haiku ISO volume ID fails", not branding(
	"Welcome to the Renga boot loader!", "haiku-r1~beta6-x86_64")
	["branding.iso_volume_id"])
expect("branding: haiku nightly-style ID with a renga prefix fails",
	not branding("Welcome to the Renga boot loader!",
		"renga-haiku-nightly")["branding.iso_volume_id"])

class IdentityArgs:
	profile = "renga-raw"

def repository_priority(priorities, noise=True):
	"""Runs check_image_identity on a serial log whose "pkgman list-repos"
	output gives the repositories these priorities (name -> number), with
	package_daemon lines in between as in real runs. Returns the verdict of
	image.repository_priority."""
	directory = tempfile.mkdtemp()
	lines = ['  Volume Name: "Renga"',
		"CE-INFO package repositories: " + " ".join(priorities),
		"CE-INFO pkgman list-repos:"]
	for name, priority in priorities.items():
		lines.append("        " + name)
		lines.append("\t\tbase-url:  https://example.invalid/" + name)
		if noise:
			lines.append("package_daemon: [1:  59] Doing first boot "
				"processing #7 for package which-2.21-6-x86_64.hpkg.")
		lines.append("\t\tidentifier: tag:example.invalid," + name)
		lines.append("\t\tpriority:  %d" % priority)
	lines.append("CE-INFO running nvme_test")
	with open(os.path.join(directory, "serial.log"), "w") as serial:
		serial.write("\r\n".join(lines) + "\r\n")
	report = {}
	ce_test.check_image_identity(IdentityArgs, directory, report)
	return {c["name"]: c["pass"] for c in report["host_checks"]}[
		"image.repository_priority"]

expect("identity: Renga 1 over Haiku 2 and HaikuPorts 2 passes",
	repository_priority({"Haiku": 2, "HaikuPorts": 2, "Renga": 1}))
# Since batch 17 Renga images do not configure Haiku's repository at all.
expect("identity: Renga 1, HaikuPorts 2, no Haiku passes",
	repository_priority({"HaikuPorts": 2, "Renga": 1}))
expect("identity: Renga and HaikuPorts both 1 fails",
	not repository_priority({"Haiku": 2, "HaikuPorts": 1, "Renga": 1}))
expect("identity: Renga and Haiku both 1 fails (Haiku's nightly would "
	"replace Renga's system packages)",
	not repository_priority({"Haiku": 1, "HaikuPorts": 2, "Renga": 1}))
expect("identity: HaikuPorts better than Renga fails",
	not repository_priority({"Haiku": 2, "HaikuPorts": 1, "Renga": 3}))
expect("identity: no Renga fails",
	not repository_priority({"Haiku": 2, "HaikuPorts": 2}))
expect("identity: a name line after package_daemon's prefix counts "
	"(20261129-123406)",
	ce_test.repository_priorities("CE-INFO pkgman list-repos:\r\n"
		"package_daemon: [10236391:    72]         HaikuPorts\r\n"
		"Doing first boot processing #64 for package zip.hpkg.\r\n"
		"\t\tpriority:  2\r\n        Renga\r\n\t\tpriority:  1\r\n")
		== {"HaikuPorts": 2, "Renga": 1})
expect("identity: priority after the list (another CE- line) is ignored",
	not repository_priority({"HaikuPorts": 2}, noise=False)
	and ce_test.repository_priorities("CE-INFO pkgman list-repos:\r\n"
		"        Renga\r\nCE-INFO x\r\n\t\tpriority:  1\r\n") == {})
expect("identity: a priority line with a package_daemon prefix counts "
	"(batch 12, run 20261121-202231)",
	ce_test.repository_priorities("CE-INFO pkgman list-repos:\r\n"
		"        HaikuPorts\r\n"
		"package_daemon: [9631183:    83] \t\tpriority:  2\r\n"
		"        Renga\r\n\t\tpriority:  1\r\n")
	== {"HaikuPorts": 2, "Renga": 1})

# Pointer devices: every attached device must have been tested in the guest
# and every pointer request carried out; an image without a desktop skips.
def pointer_checks(tests, requests, serial=""):
	directory = tempfile.mkdtemp()
	with open(os.path.join(directory, "serial.log"), "w") as log:
		log.write(serial)
	args = type("Args", (), {"pointer_devices": ["usb", "virtio"]})()
	report = {"suites": {"pointer": ["START", "DONE failures=0"]},
		"tests": [{"name": n, "pass": True, "detail": ""} for n in tests],
		"boot": {"host_requests": requests}}
	ce_test.check_pointer_devices(args, directory, report)
	return {c["name"]: c["pass"] for c in report.get("host_checks", [])}

pointerOk = {"request": "pointer usb 0 0", "accepted": True, "error": None}
both = ["pointer.usb.pos.top_left", "pointer.virtio.pos.top_left"]
expect("pointer: both devices tested passes", all(pointer_checks(both,
	[pointerOk]).values()) and len(pointer_checks(both, [pointerOk])) == 3)
expect("pointer: an attached device the guest did not test fails",
	not pointer_checks(both[:1], [pointerOk])["host.pointer_virtio_tested"])
expect("pointer: a request QEMU did not carry out fails",
	not pointer_checks(both, [pointerOk, {"request": "pointer usb 1 1",
		"accepted": True, "error": "no mouse"}])["host.pointer_requests"])
expect("pointer: no requests at all fails",
	not pointer_checks(both, [])["host.pointer_requests"])
expect("pointer: no desktop skips the checks",
	pointer_checks([], [], "CE-INFO pointer: no desktop (x), skipped\n") == {})

for words, allowed in [
		(["sendkey", "ctrl-v"], True),
		(["sendkey", "ctrl-shift-v"], True),
		(["sendkey", "alt-tab"], True),
		(["sendkey", "ret"], True),
		(["sendkey", "alt-sysrq-d"], False),
		(["sendkey", "ctrl-alt-delete"], False),
		(["sendkey", "ctrl-alt-shift-v"], False),
		(["sendkey", "ctrl-ctrl-v"], False),
		(["sendkey", "ctrl-v", "extra"], False),
		(["sendkey", "ctrl-v;quit"], False),
		(["pointer", "usb", "0", "32767"], True),
		(["pointer", "virtio", "16384", "100"], True),
		(["pointer", "usb", "32768", "0"], False),
		(["pointer", "usb", "-1", "0"], False),
		(["pointer", "ps2", "0", "0"], False),
		(["pointer", "usb", "0"], False),
		(["pointer", "usb", "0", "0;quit"], False),
		(["pointer_button", "usb", "down"], True),
		(["pointer_button", "virtio", "up"], True),
		(["pointer_button", "ps2", "down"], False),
		(["pointer_button", "usb", "right_down"], True),
		(["pointer_button", "usb", "right_middle"], False),
		(["pointer_button", "usb", "middle"], False),
		(["pointer_button", "usb"], False),
		(["key_hold", "shift", "down"], True),
		(["key_hold", "ctrl", "up"], True),
		(["key_hold", "meta_l", "down"], False),
		(["key_hold", "shift", "press"], False),
		(["key_hold", "shift"], False),
		(["pointer_rel", "40", "-30"], True),
		(["pointer_rel", "201", "0"], False),
		(["pointer_rel", "0x10", "0"], False),
		(["screenshot", "pointer_usb"], True),
		(["screenshot", "../evil"], False),
		(["screenshot", "a;quit"], False),
		(["quit"], False),
		(["block_resize", "vblk0", "128M"], True),
		(["block_resize", "hda", "128M"], False),
		(["audio_in", "700", "1300", "12000"], True),
		(["audio_in", "0", "20000", "32767"], True),
		(["audio_in", "20001", "100", "1000"], False),
		(["audio_in", "100", "100", "32768"], False),
		(["audio_in", "-5", "100", "1000"], False),
		(["audio_in", "100", "100"], False),
		(["audio_in", "100", "100", "1000;quit"], False)]:
	expect("host request %s %s" % (" ".join(words),
			"allowed" if allowed else "refused"),
		ce_test.host_request_allowed(words) == allowed)


# The spare disk (installer_destination_test): only on the test image's own
# boot of a run that selects the test (or a full run), never in the modes
# that boot other disks; a file system without sparse files is refused.
def spare_args(**changes):
	values = dict(only="", two_installs=False, other_systems=False,
		installer_upgrade=False, restore_points=False, loader_writes=False)
	values.update(changes)
	return types.SimpleNamespace(**values)


for name, args, keywords, wanted in [
		("a full run", spare_args(), {}, True),
		("--only installer_destination",
			spare_args(only="installer_destination"), {}, True),
		("--only installer_destination_test,epoll",
			spare_args(only="installer_destination_test,epoll"), {}, True),
		("--only epoll", spare_args(only="epoll"), {}, False),
		# the shape main() leaves: --only parsed into program names and an
		# empty resume selection (the first version read only text)
		("--only parsed, with the test", spare_args(
			only=["installer_destination_test", "installer_test"],
			resume_selection=[]), {}, True),
		("--only parsed, without the test", spare_args(
			only=["installer_test"], resume_selection=[]), {}, False),
		("a full run as main() leaves it",
			spare_args(only=[], resume_selection=[]), {}, True),
		("--only installer (installer_test only)",
			spare_args(only="installer"), {}, False),
		("a resumed run without the test",
			spare_args(resume_selection=["epoll_test"]), {}, False),
		("a resumed run with the test", spare_args(
			resume_selection=["installer_destination_test"]), {}, True),
		("--two-installs", spare_args(two_installs=True), {}, False),
		("--other-systems", spare_args(other_systems=True), {}, False),
		("--installer-upgrade", spare_args(installer_upgrade=True), {},
			False),
		("--restore-points", spare_args(restore_points=True), {}, False),
		("--loader-writes", spare_args(loader_writes=True), {}, False),
		("a tagged further boot", spare_args(), {"tag": "upgraded"}, False),
		("a persistent boot", spare_args(), {"persist": True}, False),
		("another disk booted as it is", spare_args(),
			{"plain_image": True}, False)]:
	expect("spare disk %s for %s" % ("attached" if wanted else "left out",
			name),
		ce_test.spare_disk_wanted(args, **keywords) == wanted)

# --mesa-upgrade (batch 14): mesa_upgrade.setup fails when the disk of the
# two boots was not made, and is no check at all in other runs.
for label, setup, wanted in [("made", "ok", True),
		("not made", "bfs_shell could not write", False),
		("never prepared", None, False)]:
	mesaReport = {} if setup is None else {"mesa_upgrade_setup": setup}
	ce_test.check_mesa_upgrade_boots(types.SimpleNamespace(
		mesa_upgrade=True), mesaReport)
	mesaChecks = [c for c in mesaReport.get("host_checks", [])
		if c["name"] == "mesa_upgrade.setup"]
	expect("mesa_upgrade.setup %s when the disk was %s"
			% ("passes" if wanted else "fails", label),
		len(mesaChecks) == 1 and mesaChecks[0]["pass"] == wanted, mesaChecks)
# Runs are offline by design: only --mesa-upgrade gets a network. The
# known-bad case: the flag must give user networking, so a nic_args() that
# ignored it (or always gave a network) fails one of the two.
expect("no network without --mesa-upgrade",
	ce_test.nic_args(types.SimpleNamespace(mesa_upgrade=False))
		== ["-nic", "none"])
expect("no network when the option is absent (other callers)",
	ce_test.nic_args(types.SimpleNamespace()) == ["-nic", "none"])
expect("user networking with --mesa-upgrade",
	ce_test.nic_args(types.SimpleNamespace(mesa_upgrade=True))
		== ["-nic", "user,model=e1000"])
# --no-hpet (relay M-32): a machine without an HPET, as VirtualBox's
# default VM, only on request
expect("no HPET with --no-hpet",
	ce_test.machine_args(types.SimpleNamespace(no_hpet=True))
		== ["-machine", "hpet=off"])
expect("the HPET stays without --no-hpet",
	ce_test.machine_args(types.SimpleNamespace(no_hpet=False)) == []
	and ce_test.machine_args(types.SimpleNamespace()) == [])
# --package-integrity (batch 17, M-3) is the other run with a network.
expect("user networking with --package-integrity",
	ce_test.nic_args(types.SimpleNamespace(mesa_upgrade=False,
		package_integrity=True)) == ["-nic", "user,model=e1000"])
expect("no network without --package-integrity",
	ce_test.nic_args(types.SimpleNamespace(mesa_upgrade=False,
		package_integrity=False)) == ["-nic", "none"])
# --network (Control Panel audit piece 11): any run, on request only
expect("user networking with --network",
	ce_test.nic_args(types.SimpleNamespace(mesa_upgrade=False,
		package_integrity=False, network=True))
		== ["-nic", "user,model=e1000"])
expect("no network without --network",
	ce_test.nic_args(types.SimpleNamespace(mesa_upgrade=False,
		package_integrity=False, network=False)) == ["-nic", "none"])
# --only mesa_upgrade_test without --mesa-upgrade would pass with no checks
# (renga-test mesa): refused
for label, only, flag, refused in [
		("--only mesa_upgrade_test", ["mesa_upgrade_test"], False, True),
		("--only epoll_test,mesa_upgrade_test",
			["epoll_test", "mesa_upgrade_test"], False, True),
		("--mesa-upgrade --only mesa_upgrade_test", ["mesa_upgrade_test"],
			True, False),
		("--only epoll_test", ["epoll_test"], False, False),
		("a full run", [], False, False)]:
	error = ce_test.mesa_upgrade_selection_error(types.SimpleNamespace(
		only=only, mesa_upgrade=flag))
	expect("%s is %s" % (label, "refused" if refused else "accepted"),
		(error is not None) == refused, error)
mesaReport = {}
ce_test.check_mesa_upgrade_boots(types.SimpleNamespace(mesa_upgrade=False),
	mesaReport)
expect("mesa_upgrade.setup is no check without --mesa-upgrade",
	not mesaReport.get("host_checks"), mesaReport)

spareDirectory = tempfile.mkdtemp()
sparePath = os.path.join(spareDirectory, "spare.img")
problem = ce_test.make_spare_disk(sparePath)
with open(sparePath, "rb") if problem is None else open(os.devnull, "rb") \
		as spareFile:
	start = spareFile.read(len(ce_test.SPARE_DISK[2]))
expect("spare disk: a sparse 16 GiB file with the marker", problem is None
	and os.path.getsize(sparePath) == ce_test.SPARE_DISK[1]
	and start == ce_test.SPARE_DISK[2], str(problem))
if problem is None:
	os.remove(sparePath)
# known bad: more allocated than allowed (a file system without sparse
# files) is refused, and no file is left behind
problem = ce_test.make_spare_disk(sparePath, max_allocated=0)
expect("spare disk: refused when the file is not sparse",
	problem is not None and "sparse" in problem
	and not os.path.exists(sparePath), str(problem))
shutil.rmtree(spareDirectory)

# The wizard disk (installer_wizard_test, batch 14, F-23): renga-* images
# booted from a disk, a selection with the test (or a full run), none of
# the modes that boot other disks; then booted with UEFI only when the
# wizard installed onto it (its marker gone), and always removed.
def wizard_args(**changes):
	values = dict(only="", profile="renga-raw", media="disk",
		two_installs=False, other_systems=False, installer_upgrade=False,
		restore_points=False, loader_writes=False, mesa_upgrade=False)
	values.update(changes)
	return types.SimpleNamespace(**values)


for name, args, wanted in [
		("a full renga-raw run", wizard_args(), True),
		("--only installer_wizard", wizard_args(only="installer_wizard"),
			True),
		("--only parsed, with the test", wizard_args(
			only=["installer_wizard_test"], resume_selection=[]), True),
		("--only installer_ui", wizard_args(only="installer_ui"), False),
		("the default profile", wizard_args(profile="default"), False),
		("--media cdrom", wizard_args(media="cdrom"), False),
		("--installer-upgrade", wizard_args(installer_upgrade=True), False),
		("--other-systems", wizard_args(other_systems=True), False),
		("--mesa-upgrade", wizard_args(mesa_upgrade=True), False)]:
	expect("wizard disk %s for %s" % ("attached" if wanted else "left out",
			name), ce_test.wizard_disk_wanted(args) == wanted)

wizardDirectory = tempfile.mkdtemp()
wizardPath = os.path.join(wizardDirectory, "wizard.img")


def make_wizard_disk(state):
	"""The wizard disk as the guest may leave it: "blank" (its marker),
	"partial" (written, no completion marker), "complete"."""
	problem = ce_test.make_spare_disk(wizardPath, disk=ce_test.WIZARD_DISK)
	if problem is None and state != "blank":
		with open(wizardPath, "r+b") as disk:
			disk.write(b"\0" * 512)
			if state == "complete":
				disk.seek(ce_test.WIZARD_COMPLETE_OFFSET)
				disk.write(ce_test.WIZARD_COMPLETE_MARKER)
	return problem


problem = make_wizard_disk("blank")
with open(wizardPath, "rb") if problem is None else open(os.devnull, "rb") \
		as wizardFile:
	start = wizardFile.read(len(ce_test.WIZARD_DISK[2]))
expect("wizard disk: a sparse 4 GiB file with its marker", problem is None
	and os.path.getsize(wizardPath) == ce_test.WIZARD_DISK[1]
	and start == ce_test.WIZARD_DISK[2], str(problem))
os.remove(wizardPath)

booted = []
savedBoot = ce_test.boot
ce_test.boot = lambda args, *a, **k: booted.append(dict(k,
	firmware=args.firmware, attachment=getattr(args, "boot_attachment",
		None), stall=args.stall,
	firmware_stall=getattr(args, "firmware_stall", None))) or True
results = {}
try:
	for firmware, state in [("uefi", "blank"), ("uefi", "partial"),
			("uefi", "complete"), ("bios", "blank"), ("bios", "partial")]:
		make_wizard_disk(state)
		runArgs = wizard_args(firmware=firmware, boot_attachment="usb",
			stall=90)
		before = len(booted)
		runReport = {}
		ce_test.run_wizard_boot(runArgs, wizardDirectory, runReport,
			wizardPath)
		ce_test.check_wizard_boot(runReport)
		results[(firmware, state)] = (len(booted) - before, runReport,
			runArgs, os.path.exists(wizardPath))
finally:
	ce_test.boot = savedBoot

for (firmware, state), (boots, runReport, runArgs, left) in results.items():
	checks = runReport.get("host_checks", [])
	if firmware == "uefi" and state == "complete":
		expect("wizard disk complete (UEFI): booted once as it is, tagged "
			"wizard, with a longer firmware stall time (--stall as it was) "
			"and no boot attachment, both put back, disk removed",
			boots == 1 and booted[-1].get("image") == wizardPath
			and booted[-1].get("tag") == "wizard"
			and booted[-1].get("firmware") == "uefi"
			and booted[-1].get("attachment") is None
			and (booted[-1].get("firmware_stall") or 0)
				>= ce_test.WIZARD_BOOT_STALL
			and booted[-1].get("stall") == 90
			and runArgs.boot_attachment == "usb" and runArgs.stall == 90
			and getattr(runArgs, "firmware_stall", None) is None
			and not left, booted[-1:])
		runReport["boots"] = {"wizard": {"status": "exited",
			"runner_finished": True}}
		runReport["host_checks"] = []
		ce_test.check_wizard_boot(runReport)
		expect("installer_wizard.boot_installed passes when the boot "
			"finished", [c["pass"] for c in runReport["host_checks"]]
			== [True], runReport)
	elif firmware == "uefi":
		# known bad: a blank or half-written disk is never booted
		expect("wizard disk %s (UEFI): not booted, removed, check fails"
			% state, boots == 0 and not left and len(checks) == 1
			and checks[0]["name"] == "installer_wizard.boot_installed"
			and not checks[0]["pass"] and state in checks[0]["detail"],
			checks)
	else:
		expect("wizard disk %s (BIOS): not booted, removed, "
			"bios_disk_untouched %s" % (state, "passes" if state == "blank"
				else "fails"),
			boots == 0 and not left and len(checks) == 1
			and checks[0]["name"] == "installer_wizard.bios_disk_untouched"
			and checks[0]["pass"] == (state == "blank"), checks)

noReport = {}
ce_test.check_wizard_boot(noReport)
expect("installer_wizard checks are no checks without the disk",
	not noReport.get("host_checks"), noReport)
# the spare disk is wanted for installer_wizard_test too
expect("spare disk attached for --only installer_wizard",
	ce_test.spare_disk_wanted(spare_args(only="installer_wizard")))
shutil.rmtree(wizardDirectory)

# The capture feed: the file must hold the requested tone everywhere (SDL
# rereads it from the start on every PCM_PREPARE), seamlessly from one second
# to the next and across rewrites, and a new tone must replace the old one
# from the reader's position on.
def feed_tones(path):
	"""Dominant (left, right) Hz and purity of 100 ms windows of a feed."""
	with open(path, "rb") as feed:
		data = feed.read()
	values = struct.unpack("<%dh" % (len(data) // 2), data)
	window = RATE // 10
	results = []
	for start in range(0, len(values) // 2 - window, RATE * 5):
		result = []
		for channel in range(2):
			chunk = values[2 * start + channel:2 * (start + window):2]
			energy = sum(x * x for x in chunk)
			best = max((440, 700, 880, 1300),
				key=lambda hz: ce_test.goertzel_power(chunk, RATE, hz))
			result.append((best, 2 * ce_test.goertzel_power(chunk, RATE, best)
				/ (window * energy) if energy else 0))
		results.append(result)
	return results

directory = tempfile.mkdtemp()
feeder = ce_test.AudioFeeder(os.path.join(directory, "feed.raw"))
windows = feed_tones(feeder.path)
expect("capture feed holds the default tone",
	len(windows) >= 5 and all(w[0][0] == 700 and w[1][0] == 1300
		and w[0][1] > 0.99 and w[1][1] > 0.99 for w in windows),
	str(windows[:2]))
feeder.set_tone(440, 880, 8000)
feeder._write_tone(12345 * 4 + 2)
windows = feed_tones(feeder.path)
expect("capture feed is rewritten with the new tone everywhere",
	all(w[0][0] == 440 and w[1][0] == 880 and w[0][1] > 0.99
		and w[1][1] > 0.99 for w in windows), str(windows[:2]))
expect("capture feed stays ahead of the reader",
	os.path.getsize(feeder.path) >= (12345 + ce_test.CAPTURE_LEAD_SECONDS
		* RATE) * 4)
# Known bad: a feed written in blocks whose phase restarts at every block
# (what an offset-independent writer would produce) must show as impure.
with open(feeder.path, "r+b") as feed:
	block = feeder._one_second((440, 880, 8000))
	feed.seek(RATE * 4 * 5 + 1000 * 4)
	feed.write(block[:RATE * 2])
windows = feed_tones(feeder.path)
expect("capture feed check notices a phase jump",
	min(w[0][1] for w in windows) < 0.9, str([w[0] for w in windows]))


# The driver phases must still be found when the Media Kit tests play other
# tones on the same card afterwards.
checks, report = analyze(good + tone(1500, 2500, 2.0) + tone(1600, 2500, 1.0))
expect("foreign tones after the phases do not disturb them",
	all(checks.values()), str(checks))
checks, report = analyze(good[:int(2.0 * RATE)] + silence(0.05)
	+ good[int(2.05 * RATE):] + tone(1500, 2500, 2.0))
expect("a gap is still found with foreign tones present",
	not checks["audio.phase1"], str(checks))


# The Media Kit phases (MEDIA_PHASES) in synthetic recordings of both cards.
def media_tone(left, right, seconds, level=1.0, rate=RATE):
	count = int(seconds * rate)
	amplitude = 5800
	return [(int(level * amplitude * math.sin(2 * math.pi * left * i / rate))
			if left else 0,
		int(amplitude * math.sin(2 * math.pi * right * i / rate))
			if right else 0) for i in range(count)]


def fade(frames, start, end):
	"""Scales frames linearly from start to end (one buffer of fade)."""
	count = len(frames)
	return [(int(l * (start + (end - start) * i / count)),
		int(r * (start + (end - start) * i / count)))
		for i, (l, r) in enumerate(frames)]


def media_recordings(volume=None, click=False, drop_phase=None, pace=1.0):
	"""Synthetic recordings of the Media Kit phases; volume (A's level in
	the volume phase), click (B cut off on the second card) and drop_phase
	(a predicate on audio.wav frames to leave out) make known-bad ones.
	pace scales the second card's tones (a sink resampling to a card that
	runs slow raises them in its file, F-31 clock-drift correction)."""
	gain12 = ce_test.mixer_gain(-12.0412) if volume is None else volume
	gain6 = ce_test.mixer_gain(-6.0206)
	wav = silence(0.5) + media_tone(1500, 2500, 2.0) \
		+ media_tone(1600, 2500, 2.0, gain12) + media_tone(0, 2600, 1.5) \
		+ media_tone(1800, 0, 2.0) + media_tone(1800, 2750, 1.5) \
		+ media_tone(1900, 0, 2.0, gain6) + silence(0.5)
	b = media_tone(0, 2700 * pace, 2.0)
	sdl = silence(0.5) + fade(b[:1024], 0, 1) + b[1024:-1024] \
		+ fade(b[-1024:], 1, 0) + silence(0.5)
	b = media_tone(0, 2750 * pace, 1.5)
	# Known bad: the stream cut off without its fade-out when it moves
	# back to the default output.
	sdl += fade(b[:1024], 0, 1) + b[1024:-1024] \
		+ (b[-1024:-700] if click else fade(b[-1024:], 1, 0))
	sdl += silence(0.5) + media_tone(0, 2800 * pace, 1.5) + silence(0.3) \
		+ media_tone(0, 2850 * pace, 1.5) + media_tone(2000 * pace, 2900 * pace, 1.5)
	directory = tempfile.mkdtemp()
	write_wav(os.path.join(directory, "audio.wav"),
		[f for f in wav if drop_phase is None or not drop_phase(f)])
	with open(os.path.join(directory, "sdl-out.raw"), "wb") as raw:
		raw.write(b"".join(struct.pack("<hh", l, r) for l, r in sdl))
	report = {}
	ce_test.analyze_media_audio(directory, report)
	return {c["name"]: c for c in report["media_audio"]["checks"]}


checks = media_recordings()
expect("media phases: clean recordings pass",
	all(c["pass"] for c in checks.values()),
	str([c["detail"] for c in checks.values() if not c["pass"]]))
checks = media_recordings(pace=1.007)
expect("media phases: tones 0.7 % high on the second card pass",
	all(c["pass"] for c in checks.values()),
	str([c["detail"] for c in checks.values() if not c["pass"]]))
checks = media_recordings(pace=1.04)
expect("media phases: tones 4 % off on the second card fail",
	not checks["media_audio.route_second_card"]["pass"],
	checks["media_audio.route_second_card"]["detail"])

# Regression (sound_audio.mirror_second, intermittent): the second card's
# clock-drift correction raises its tones 0.28-0.70 %, and on a fixed 0.2 %
# grid a 5 kHz tone between two of its frequencies only reached a purity of
# about 0.58, so with noise some windows fell under 0.5 and split the
# tone's segment (failed runs: +3252, +6961 and +6911 ppm). Every offset
# in the search range keeps every window well above the threshold.
def drifted_tone(hz, seconds, ppm, noise, seed):
	import random
	generator = random.Random(seed)
	step = 2 * math.pi * hz * (1 + ppm / 1e6) / RATE
	return [int(5800 * math.sin(step * i) + generator.gauss(0, noise))
		for i in range(int(seconds * RATE))]


window = RATE // 10
sweep = list(range(0, 7501, 100))
samples = []
for ppm in sweep:
	samples += drifted_tone(4970, 0.3, ppm, 600, ppm)
labels = ce_test.tone_windows(samples, RATE, ce_test.SOUND_FREQUENCIES,
	window, ce_test.TONE_SPREAD)
weak = ["%+d ppm: %s %.3f" % (sweep[i // 3], label, purity)
	for i, (label, purity, _) in enumerate(labels)
	if label != 4970 or purity < 0.8]
expect("tone search: 4970 Hz 0 to +7500 ppm stays pure in every window",
	len(labels) == 3 * len(sweep) and not weak,
	"%d of %d windows weak; %s" % (len(weak), len(labels),
		"; ".join(weak[:6])))
# Review of the above: every candidate's grid holds its own frequency, so an
# undrifted tone keeps its name (5020 Hz came out as 4970's +1 % and 5070
# as 5020's, which hid a tone sound_audio.mirror_off_second must not hear).
for name, candidates in (("sound", ce_test.SOUND_FREQUENCIES),
		("media", ce_test.MEDIA_FREQUENCIES)):
	samples = []
	for hz in candidates:
		samples += drifted_tone(hz, 0.2, 0, 0, hz)
	labels = ce_test.tone_windows(samples, RATE, candidates, window,
		ce_test.TONE_SPREAD)
	wrong = ["%d Hz: %s" % (candidates[i // 2], label)
		for i, (label, _, _) in enumerate(labels)
		if label != candidates[i // 2]]
	expect("tone search: undrifted %s candidates keep their names" % name,
		len(labels) == 2 * len(candidates) and not wrong,
		"; ".join(sorted(set(wrong))))
for hz in (5020, 5070):
	labels = ce_test.tone_windows(drifted_tone(hz, 0.5, 0, 600, hz), RATE,
		ce_test.SOUND_FREQUENCIES, window, ce_test.TONE_SPREAD)
	expect("tone search: an undrifted %d Hz tone is %d Hz" % (hz, hz),
		all(label == hz for label, _, _ in labels),
		str([(label, round(purity, 3)) for label, purity, _ in labels]))
for ppm in (3200, 3252, 6911, 6961):
	left = drifted_tone(4920, 2.0, ppm, 600, ppm)
	right = drifted_tone(4970, 2.0, ppm, 600, ppm + 1)
	quiet = [0] * (RATE // 2)
	directory = tempfile.mkdtemp()
	path = os.path.join(directory, "sdl-out.raw")
	with open(path, "wb") as raw:
		raw.write(b"".join(struct.pack("<hh", l, r)
			for l, r in zip(quiet + left + quiet, quiet + right + quiet)))
	_, _, segments = ce_test.media_segments(path, ce_test.read_raw_audio,
		ce_test.SOUND_FREQUENCIES, ce_test.TONE_SPREAD)
	shutil.rmtree(directory)
	toned = [(s["key"], s["seconds"]) for s in segments
		if s["key"] != (None, None)]
	expect("tone search: L 4920 / R 4970 Hz at %+d ppm is one segment" % ppm,
		len(toned) == 1 and toned[0][0] == (4920, 4970)
			and toned[0][1] >= 1.9, str(toned))
checks = media_recordings(volume=0.5)
expect("media phases: a wrong application volume fails",
	not checks["media_audio.app_volume"]["pass"],
	checks["media_audio.app_volume"]["detail"])
checks = media_recordings(click=True)
expect("media phases: a stream cut off on the second card fails",
	not checks["media_audio.route_click_free"]["pass"],
	checks["media_audio.route_click_free"]["detail"])
# Known bad: B never left the default output (its 2750 Hz phase is missing
# from audio.wav).
directory = tempfile.mkdtemp()
frames = silence(0.5) + media_tone(1500, 2500, 2.0) + silence(0.5)
write_wav(os.path.join(directory, "audio.wav"), frames)
with open(os.path.join(directory, "sdl-out.raw"), "wb") as raw:
	raw.write(b"\0" * 48000 * 4)
report = {}
ce_test.analyze_media_audio(directory, report)
missing = {c["name"]: c["pass"] for c in report["media_audio"]["checks"]}
expect("media phases: missing phases fail",
	missing["media_audio.both"] and not missing["media_audio.route_back"]
		and not missing["media_audio.route_second_card"]
		and not missing["media_audio.route_click_free"], str(missing))


# The usb_audio_test phases (USB_AUDIO_PHASES) in synthetic recordings of
# QEMU's usb-audio devices: the first plug-in's usb-0.wav, the second's
# usb-1.wav. QEMU plays at 240/255 at 0 dB (qemu_usb_audio_gain()).
def usb_tone(left, right, seconds, level):
	count = int(seconds * RATE)
	return [(int(level * 12000 * math.sin(2 * math.pi * left * i / RATE)),
		int(level * 12000 * math.sin(2 * math.pi * right * i / RATE)))
		for i in range(count)]


def usb_recordings(volume=None, leak_mute=False, gap=False, no_replug=False):
	media_tone = usb_tone
	zero = ce_test.qemu_usb_audio_gain(0)
	low = ce_test.qemu_usb_audio_gain(-40) if volume is None else volume
	first = silence(0.4) + media_tone(600, 900, 2.0, zero)
	first += media_tone(650, 950, 1.5, low)
	first += media_tone(700, 1000, 1.0, zero) if leak_mute else silence(1.0)
	restart = media_tone(750, 1050, 1.5, zero)
	if gap:
		restart = restart[:24000] + silence(0.3) + restart[24000:]
	first += silence(0.2) + restart + media_tone(800, 1100, 1.5, zero)
	directory = tempfile.mkdtemp()
	write_wav(os.path.join(directory, "usb-0.wav"), first)
	if not no_replug:
		write_wav(os.path.join(directory, "usb-1.wav"), silence(0.3)
			+ media_tone(850, 1150, 1.5, zero) + silence(0.2))
	report = {}
	ce_test.analyze_usb_audio(directory, report)
	return {c["name"]: c for c in report["usb_audio_out"]["checks"]}


checks = usb_recordings()
expect("usb audio: clean recordings pass",
	all(c["pass"] for c in checks.values()),
	str([c["detail"] for c in checks.values() if not c["pass"]]))
checks = usb_recordings(volume=ce_test.qemu_usb_audio_gain(-20))
expect("usb audio: a wrong feature unit volume fails",
	not checks["usb_audio_out.volume"]["pass"],
	checks["usb_audio_out.volume"]["detail"])
checks = usb_recordings(leak_mute=True)
expect("usb audio: a muted phase that plays fails",
	not checks["usb_audio_out.mute"]["pass"],
	checks["usb_audio_out.mute"]["detail"])
checks = usb_recordings(gap=True)
expect("usb audio: a gap in a phase fails",
	not checks["usb_audio_out.restart"]["pass"],
	checks["usb_audio_out.restart"]["detail"])
checks = usb_recordings(no_replug=True)
expect("usb audio: no recording of the second plug-in fails",
	"usb_audio_out.recording" in checks
		and not checks["usb_audio_out.recording"]["pass"], str(list(checks)))
expect("usb audio: hot-plug requests are checked",
	ce_test.host_request_allowed(["usb_audio", "add"])
		and ce_test.host_request_allowed(["usb_audio", "remove"])
		and not ce_test.host_request_allowed(["usb_audio", "device_add",
			"virtio-net"])
		and not ce_test.host_request_allowed(["usb_audio"]))


# media_usb_test's phases (MEDIA_USB_PHASES): usb-2.wav and usb-3.wav are
# the last two usb-<n>.wav files, whatever ran before.
def media_usb_recordings(fallback=True, second=True):
	directory = tempfile.mkdtemp()
	for n in (0, 1):
		write_wav(os.path.join(directory, "usb-%d.wav" % n), silence(0.5))
	write_wav(os.path.join(directory, "usb-2.wav"), silence(0.3)
		+ usb_tone(1110, 0, 2.0, 0.9) + usb_tone(1230, 3170, 2.5, 0.9)
		+ silence(0.2))
	if second:
		write_wav(os.path.join(directory, "usb-3.wav"), silence(0.3)
			+ usb_tone(1410, 3350, 2.5, 0.9))
	wav = silence(0.3) + usb_tone(0, 3110, 2.0, 0.9) + silence(1.0)
	if fallback:
		wav += usb_tone(1350, 3290, 2.5, 0.9)
	write_wav(os.path.join(directory, "audio.wav"), wav + silence(0.3))
	report = {}
	ce_test.analyze_media_usb_audio(directory, report)
	return {c["name"]: c for c in report["media_usb_audio"]["checks"]}


checks = media_usb_recordings()
expect("media usb: clean recordings pass",
	all(c["pass"] for c in checks.values()),
	str([c["detail"] for c in checks.values() if not c["pass"]]))
checks = media_usb_recordings(fallback=False)
expect("media usb: no fallback after the unplug fails",
	not checks["media_usb_audio.unplugged_fallback"]["pass"],
	checks["media_usb_audio.unplugged_fallback"]["detail"])
checks = media_usb_recordings(second=False)
expect("media usb: a missing second plug-in fails",
	not all(c["pass"] for c in checks.values()), str(list(checks)))


# media_routing_test's route by name (F-58): A's tone on a usb-<n>.wav.
def routing_recordings(present=True):
	directory = tempfile.mkdtemp()
	write_wav(os.path.join(directory, "usb-0.wav"), silence(0.5))
	write_wav(os.path.join(directory, "usb-1.wav"), silence(0.3)
		+ usb_tone(ce_test.ROUTING_USB_TONE if present else 0, 0, 2.0, 0.9)
		+ silence(0.2))
	report = {}
	ce_test.analyze_routing_audio(directory, report)
	return report["host_checks"][0]


check = routing_recordings()
expect("routing: the routed tone on the USB device passes", check["pass"],
	check["detail"])
check = routing_recordings(present=False)
expect("routing: no tone on the USB device fails", not check["pass"],
	check["detail"])


# media_routing_test's loopback-only phase (F-58, O-2).
def loopback_only_recordings(leak=False, phase=True):
	directory = tempfile.mkdtemp()
	wav = silence(0.3)
	if phase:
		wav += usb_tone(ce_test.ROUTING_SILENT_TONE if leak else 0,
			ce_test.ROUTING_AUDIBLE_TONE, 2.0, 1.0)
	write_wav(os.path.join(directory, "audio.wav"), wav + silence(0.3))
	report = {}
	ce_test.analyze_loopback_only_audio(directory, report)
	return report["host_checks"][0]


check = loopback_only_recordings()
expect("loopback only: A silent, B heard passes", check["pass"],
	check["detail"])
check = loopback_only_recordings(leak=True)
expect("loopback only: A heard on the card fails", not check["pass"],
	check["detail"])
check = loopback_only_recordings(phase=False)
expect("loopback only: no phase at all fails", not check["pass"],
	check["detail"])


# media_routing_test's transient loopback-only team (F-58 batch 2, O-18):
# D's tone must be on no card; a nearby tone (D's next process, 5550 Hz) is
# not mistaken for it.
def transient_recordings(leak=0.0):
	directory = tempfile.mkdtemp()
	wav = silence(0.3) + usb_tone(5550, ce_test.ROUTING_AUDIBLE_TONE, 1.5,
		1.0)
	if leak:
		wav += usb_tone(ce_test.ROUTING_TRANSIENT_TONE,
			ce_test.ROUTING_AUDIBLE_TONE, leak, 1.0)
	write_wav(os.path.join(directory, "audio.wav"), wav + silence(0.3))
	report = {}
	ce_test.analyze_loopback_only_audio(directory, report)
	return [c for c in report["host_checks"]
		if c["name"] == "media_routing_audio.transient_silent"][0]


check = transient_recordings()
expect("transient loopback only: D on no card passes", check["pass"],
	check["detail"])
check = transient_recordings(leak=0.3)
expect("transient loopback only: D's first 0.3 s on the card fails",
	not check["pass"], check["detail"])


# media_sound_test's phases (SOUND_PHASES): the Audio preferences'
# master volume, mute, output menu and per-application output menu.
def sound_recordings(master=None, mute_leaks=False, stays_default=False):
	gain = ce_test.mixer_gain(-12) if master is None else master
	wav = silence(0.4) + media_tone(4100, 4150, 1.6) \
		+ media_tone(4200, 4250, 1.6, gain)
	wav += media_tone(4300, 4350, 1.2) if mute_leaks else silence(1.2)
	sdl = silence(4.8)
	if stays_default:
		wav += media_tone(4400, 4450, 1.6)
		sdl += silence(1.6)
	else:
		wav += silence(1.6)
		sdl += media_tone(4400, 4450, 1.6)
	wav += media_tone(4500, 4550, 1.6) + media_tone(4600, 0, 1.6) \
		+ silence(0.3)
	sdl += silence(1.6) + media_tone(0, 4650, 1.6) + silence(0.3)
	# "Also play on" the second card (both cards), then off (the default
	# one only); added to SOUND_PHASES with audio routing (batch 11) but
	# not here until batch 13, which is why this case failed since then.
	wav += media_tone(4920, 4970, 1.6) + silence(0.3) \
		+ media_tone(5020, 5070, 1.6) + silence(0.3)
	sdl += media_tone(4920, 4970, 1.6) + silence(0.3) + silence(1.6) \
		+ silence(0.3)
	directory = tempfile.mkdtemp()
	write_wav(os.path.join(directory, "audio.wav"), wav)
	with open(os.path.join(directory, "sdl-out.raw"), "wb") as raw:
		raw.write(b"".join(struct.pack("<hh", l, r) for l, r in sdl))
	report = {}
	ce_test.analyze_sound_audio(directory, report)
	return {c["name"]: c for c in report["sound_audio"]["checks"]}


checks = sound_recordings()
expect("sound settings: clean recordings pass",
	all(c["pass"] for c in checks.values()),
	str([c["detail"] for c in checks.values() if not c["pass"]]))
checks = sound_recordings(master=1.0)
expect("sound settings: a master volume that did nothing fails",
	not checks["sound_audio.master_volume"]["pass"],
	checks["sound_audio.master_volume"]["detail"])
checks = sound_recordings(mute_leaks=True)
expect("sound settings: sound while muted fails",
	not checks["sound_audio.master_mute"]["pass"],
	checks["sound_audio.master_mute"]["detail"])
checks = sound_recordings(stays_default=True)
expect("sound settings: an output menu that did not move the sound fails",
	not checks["sound_audio.default_output_second"]["pass"],
	checks["sound_audio.default_output_second"]["detail"])


# Screenshots of the audio controls: saved and not blank.
try:
	from PIL import Image
	directory = tempfile.mkdtemp()
	picture = Image.new("RGB", (64, 64), (40, 90, 150))
	for x in range(8, 40):
		for y in range(8, 30):
			picture.putpixel((x, y), (200 + x % 3, 200, 200 - y % 5))
	picture.save(os.path.join(directory, "screen-shown.png"))
	Image.new("RGB", (64, 64), (0, 0, 0)).save(
		os.path.join(directory, "screen-black.png"))

	def screenshots(names):
		report = {}
		ce_test.check_screenshots(directory, report, names, "shots")
		return report["host_checks"][0]["pass"]

	expect("screenshots: a saved screen passes", screenshots(["shown"]))
	expect("screenshots: a missing one fails", not screenshots(["shown",
		"missing"]))
	expect("screenshots: a blank one fails", not screenshots(["black"]))

	# hw_cursor.software_drag_drawn (F-59): the software cursor showed
	# the 300x300 red drag bitmap, or did not.
	def drag_drawn(size):
		shot = tempfile.mkdtemp()
		picture = Image.new("RGB", (640, 480), (40, 90, 150))
		if size:
			for x in range(100, 100 + size):
				for y in range(60, 60 + size):
					picture.putpixel((x, y), (255, 0, 0))
		picture.save(os.path.join(shot, "screen-hw_cursor_software_drag.png"))
		report = {}
		ce_test.check_hw_cursor_drag(shot, report)
		return report["host_checks"][0]["pass"]

	expect("hw_cursor: a drawn drag bitmap passes", drag_drawn(300))
	expect("hw_cursor: no drag bitmap fails", not drag_drawn(0))
	expect("hw_cursor: a pointer-sized one fails", not drag_drawn(64))
	missing = {}
	ce_test.check_hw_cursor_drag(tempfile.mkdtemp(), missing)
	expect("hw_cursor: a missing screenshot fails",
		not missing["host_checks"][0]["pass"])
except ImportError:
	print("skip screenshot checks (no Pillow)")


# --other-systems: the checks of other_systems_checks(), from serial logs
# like those of real runs (BIOS and UEFI), and broken variants of them.
EFI_GOOD = """boot menu: other system 1: "Windows Boot Manager" (\\EFI\\Microsoft\\Boot\\bootmgfw.efi on EFI volume 2)
boot menu: other system 2: "Ubuntu" (\\EFI\\ubuntu\\shimx64.efi on EFI volume 2)
boot menu: "Windows Boot Manager" in 3 s unless a key is pressed
boot menu: timeout, choosing "Windows Boot Manager"
boot menu: starting "Windows Boot Manager" (x)
CE-OTHEROS started windows-efi
CE-OTHEROS windows-efi device handle: yes
CE-OTHEROS windows-efi returning
boot menu: "Windows Boot Manager" returned: No error
boot menu: probe step took 600 ms
boot menu: found other media 3: "Boot other media: USB drive" (\\EFI\\BOOT\\BOOTX64.EFI on the USB drive)
boot menu: CD/DVD: no media after 0 ms
CE-OTHEROS started ubuntu-shim
CE-OTHEROS ubuntu-shim device handle: yes
CE-OTHEROS started removable-usb
CE-OTHEROS removable-usb device handle: yes
boot menu: key 'b'
CE-HARNESS START
"""
BIOS_GOOD = ("""Welcome to the Renga boot loader!
boot menu: other system 1: "Windows" (partition 2 of BIOS drive 0x81)
boot menu: other system 2: "Hard disk 2" (the master boot record of BIOS drive 0x81)
boot menu: "Continue booting" in 3 s unless a key is pressed
CE-OTHEROS started bios-windows dl=81 lba=%08x
Welcome to the Renga boot loader!
CE-OTHEROS started bios-mbr dl=81 lba=00000000
Welcome to the Renga boot loader!
boot menu: found other media 3: "Boot other media: Floppy disk A:" (the floppy disk in drive A:)
CE-OTHEROS started bios-floppy dl=00 lba=00000000
Welcome to the Renga boot loader!
boot menu: timeout, choosing "Continue booting"
CE-HARNESS START
""" % ce_test.OTHER_WINDOWS[0])
MENU_GOOD = {"keys": [{"key": "1", "sent": 1.0, "logged": 1.01},
	{"key": "up", "sent": 2.0, "logged": 2.45}]}


def other_systems(firmware, text, menu=MENU_GOOD):
	checks = ce_test.other_systems_checks(firmware, text, menu)
	return {c["name"]: c["pass"] for c in checks}


for firmware, good in (("uefi", EFI_GOOD), ("bios", BIOS_GOOD)):
	results = other_systems(firmware, good)
	expect("other systems (%s): a good run passes" % firmware,
		all(results.values()), str(results))
	results = other_systems(firmware, good, {"keys": [{"key": "1",
		"sent": 1.0, "logged": 3.0}]})
	expect("other systems (%s): a key answered after 2 s fails" % firmware,
		not results["other_media.responsive"])
	results = other_systems(firmware, good, {"keys": [{"key": "1",
		"sent": 1.0, "logged": None}]})
	expect("other systems (%s): an unanswered key fails" % firmware,
		not results["other_media.responsive"])
	results = other_systems(firmware, good.replace("CE-HARNESS START", ""))
	expect("other systems (%s): Renga not booted afterwards fails" % firmware,
		not results["other_systems.continued"])

results = other_systems("uefi", EFI_GOOD.replace("shimx64", "grubx64"))
expect("other systems: GRUB chosen over shim fails",
	not results["other_systems.detect_shim"])
results = other_systems("uefi", EFI_GOOD.replace(
	"boot menu: timeout, choosing \"Windows Boot Manager\"\n", ""))
expect("other systems: default not started by the countdown fails",
	not results["other_systems.default_started"])
results = other_systems("uefi", EFI_GOOD.replace(
	"windows-efi device handle: yes", "windows-efi device handle: no"))
expect("other systems: a loader without its device handle fails",
	not results["other_systems.default_started"])
results = other_systems("uefi", EFI_GOOD.replace(
	"boot menu: \"Windows Boot Manager\" returned: No error\n", ""))
expect("other systems: no return to the menu fails",
	not results["other_systems.returned"])
results = other_systems("uefi", EFI_GOOD.replace(
	"probe step took 600 ms", "probe step took 4000 ms"))
expect("other systems: a 4 s probe step fails",
	not results["other_media.responsive"])
results = other_systems("uefi", EFI_GOOD + 'boot menu: other system 4: '
	'"EFI fallback loader" (\\EFI\\BOOT\\BOOTX64.EFI on EFI volume 2)\n')
expect("other systems: the fallback loader listed next to others fails",
	not results["other_systems.no_duplicates"])
results = other_systems("uefi", EFI_GOOD.replace(
	"CD/DVD: no media after 0 ms", "CD/DVD: no answer, skipped for now"))
expect("other systems: no answer from the empty CD drive fails",
	not results["other_media.empty_drive"])
results = other_systems("bios", BIOS_GOOD + 'boot menu: other system 4: '
	'"Windows" (partition 3 of BIOS drive 0x81)\n')
expect("other systems: the inactive NTFS volume listed fails",
	not results["other_systems.no_duplicates"]
	and not results["other_systems.detect_windows"])
results = other_systems("bios", BIOS_GOOD.replace("bios-windows dl=81",
	"bios-windows dl=80"))
expect("other systems: a boot record started with the wrong DL fails",
	not results["other_systems.chainload_partition"])
results = other_systems("bios", BIOS_GOOD.replace(
	"CE-OTHEROS started bios-floppy dl=00 lba=00000000\n", ""))
expect("other systems: the floppy not started fails",
	not results["other_media.found"])


# --installer-upgrade: the host checks of the second and third boot.
class InstallerArgs:
	installer_upgrade = True


def installer_checks(setup, boots, oldstate_log):
	directory = tempfile.mkdtemp()
	os.makedirs(os.path.join(directory, "oldstate"))
	with open(os.path.join(directory, "oldstate", "serial.log"), "w") as f:
		f.write(oldstate_log)
	report = {"installer_setup": setup, "boots": boots}
	ce_test.check_installer_boots(InstallerArgs, directory, report)
	return {c["name"]: c["pass"] for c in report["host_checks"]}


GOOD_SETUP = "OldHaiku and OldHaiku2: 25 packages, ..."
GOOD_BOOTS = {"upgraded": {"status": "exited", "runner_finished": True},
	"oldstate": {"status": "exited", "runner_finished": True}}
CHOSEN = ('boot menu: volume "Renga"\n'
	'boot menu: volume "OldHaiku - Renga"\n'
	'boot menu: package state "2026-11-11 01:46:09" chosen\n')
results = installer_checks(GOOD_SETUP, GOOD_BOOTS, CHOSEN)
expect("installer: a good run passes", all(results.values()), str(results))
results = installer_checks(GOOD_SETUP, GOOD_BOOTS,
	CHOSEN.replace("OldHaiku - Renga", "OldHaiku"))
expect("installer: a volume listed without its system fails (F-59)",
	not results["installer.boot_menu_system"])
results = installer_checks("bfs_shell: error", GOOD_BOOTS, CHOSEN)
expect("installer: failed disk setup fails", not results["installer.setup"])
results = installer_checks(GOOD_SETUP, {"upgraded": {"status": "exited",
	"runner_finished": True}, "oldstate": {"status": "stall",
	"runner_finished": False}}, CHOSEN)
expect("installer: the old state not booting fails",
	not results["installer.boot_oldstate"])
results = installer_checks(GOOD_SETUP, {"oldstate": GOOD_BOOTS["oldstate"]},
	CHOSEN)
expect("installer: the upgraded disk not booted fails",
	not results["installer.boot_upgraded"])
results = installer_checks(GOOD_SETUP, GOOD_BOOTS,
	'boot menu: package state "Latest state" chosen\n')
expect("installer: the latest state chosen fails",
	not results["installer.old_state_chosen"])
results = installer_checks(GOOD_SETUP, GOOD_BOOTS, "")
expect("installer: no state chosen fails",
	not results["installer.old_state_chosen"])


# The low-latency mode's tone on the default output (sound_latency_test).
def latency_check(frames):
	directory = tempfile.mkdtemp()
	write_wav(os.path.join(directory, "audio.wav"), frames)
	report = {}
	ce_test.analyze_latency_audio(directory, report)
	return [c for c in report["host_checks"]
		if c["name"] == "media_latency.device_continuous"][0]


def gapped(frames, positions, length):
	frames = list(frames)
	for position in positions:
		frames[position:position + length] = [(0, 0)] * length
	return frames


latency_tone = tone(3100, 3300, 6.0)
check = latency_check(silence(0.5) + latency_tone + silence(0.5))
expect("latency: a clean low-latency tone passes", check["pass"],
	check["detail"])
check = latency_check(silence(0.5) + gapped(latency_tone, [96000], 256)
	+ silence(0.5))
expect("latency: one dropped period is tolerated", check["pass"],
	check["detail"])
check = latency_check(silence(0.5) + gapped(latency_tone, [48000, 144000],
	256) + silence(0.5))
expect("latency: two dropped periods fail", not check["pass"],
	check["detail"])
check = latency_check(silence(0.5) + gapped(latency_tone, [96000], 2048)
	+ silence(0.5))
expect("latency: a long dropout fails", not check["pass"], check["detail"])
check = latency_check(silence(0.5) + tone(3100, 3300, 3.0) + silence(0.5))
expect("latency: a tone too short (cut off) fails", not check["pass"],
	check["detail"])

# Crash reports (F-51): the announced debugger entries, and that a panic
# outside them (or a different one inside them) is still a kernel problem.
CRASH_SERIAL_GOOD = ("CE-HARNESS START\r\n"
	"CE-INFO crashlog: entering the kernel debugger on purpose\r\n"
	"CE-HOST kdl_reboot\r\nkdl: read\r\n"
	"PANIC: requested from kdl driver.\r\n"
	"Welcome to Kernel Debugging Land...\r\nkdebug> reboot\r\n"
	"CE-HARNESS START\r\n"
	"CE-INFO crashlog: entering the kernel debugger on purpose\r\n"
	"CE-HOST kdl_reboot\r\nUSER: CE crash test\r\n"
	"Welcome to Kernel Debugging Land...\r\nkdebug> reboot\r\n"
	"CE-HARNESS START\r\n"
	"CE-INFO crashlog: entering the kernel debugger on purpose\r\n"
	"CE-HOST kdl_unattended\r\nUSER: CE crash test unattended\r\n"
	"Welcome to Kernel Debugging Land...\r\n"
	"Restarting (no key in the kernel debugger)...\r\n"
	"CE-HARNESS START\r\nCE-HARNESS END\r\n")


def crash_checks(serial, entries, unanswered=0):
	directory = tempfile.mkdtemp()
	with open(os.path.join(directory, "serial.log"), "w") as serialFile:
		serialFile.write(serial)
	report = {"boot": {"expected_kdl": entries,
		"expected_kdl_unanswered": unanswered}}
	ce_test.parse_serial(directory, report)
	ce_test.check_crashlog(directory, report)
	check = [c for c in report["host_checks"]
		if c["name"] == "crashlog.debugger_reboots"][0]
	return check["pass"], report.get("problems", []), \
		report.get("kernel_debugger"), check["detail"]

ANSWERED = [{"answered": True, "error": None,
		"message": "PANIC: requested from kdl driver."},
	{"answered": True, "error": None, "message": "USER: CE crash test"},
	{"answered": True, "error": None,
		"message": "USER: CE crash test unattended"}]
passed, problems, kdl, detail = crash_checks(CRASH_SERIAL_GOOD, ANSWERED)
expect("crashlog: three answered debugger entries pass", passed and not problems
	and kdl is None, "%s %s" % (detail, problems))
passed, problems, kdl, detail = crash_checks(CRASH_SERIAL_GOOD,
	ANSWERED[:1] + [{"answered": False, "error": "no debugger prompt",
		"message": None}])
expect("crashlog: an unanswered debugger entry fails", not passed, detail)
passed, problems, kdl, detail = crash_checks(CRASH_SERIAL_GOOD.replace(
	"CE-HARNESS START\r\nCE-HARNESS END", "CE-HARNESS END"), ANSWERED)
expect("crashlog: a reboot that never came back fails", not passed, detail)
# batch 13, --smp 2: the last boot's start printed in the middle of a
# driver's line by the other CPU (the variant must differ from the fixture,
# or the case would pass on the fixture alone)
MID_LINE = CRASH_SERIAL_GOOD.replace(
	"kernel debugger)...\r\nCE-HARNESS START\r\nCE-HARNESS END",
	"kernel debugger)...\r\netherpci: init_driver CE-HARNESS START Haiku"
	"\r\nCE-HARNESS END")
passed, problems, kdl, detail = crash_checks(MID_LINE, ANSWERED)
expect("crashlog: a runner start in the middle of a driver's line counts",
	passed and MID_LINE != CRASH_SERIAL_GOOD, detail)
passed, problems, kdl, detail = crash_checks(CRASH_SERIAL_GOOD, ANSWERED,
	unanswered=1)
expect("crashlog: an announced entry that never came fails", not passed,
	detail)
passed, problems, kdl, detail = crash_checks(CRASH_SERIAL_GOOD.replace(
	"PANIC: requested from kdl driver.", "PANIC: vm_page_fault: bad"),
	ANSWERED)
expect("crashlog: another panic inside the announced entry is a problem",
	len(problems) > 0, str(problems))
passed, problems, kdl, detail = crash_checks(CRASH_SERIAL_GOOD.replace(
	"CE-HARNESS END", "PANIC: requested from kdl driver.\r\n"
	"Welcome to Kernel Debugging Land...\r\nCE-HARNESS END"), ANSWERED)
expect("crashlog: the same panic outside an announced entry is a problem",
	len(problems) > 0 and kdl is not None, str(problems))


# crashlog.debugger_hint (F-59)
def kdl_hint(entries):
	# as main() reports them: the debugger's output in kdl-expected-<n>.log
	directory = tempfile.mkdtemp()
	expected = []
	for index, entry in enumerate(entries):
		name = "kdl-expected-%d.log" % (index + 1)
		with open(os.path.join(directory, name), "w") as log:
			log.write(entry["text"])
		expected.append({"answered": entry["answered"],
			"answer": entry["answer"], "log": name})
	report = {"boot": {"expected_kdl": expected}}
	ce_test.check_kdl_hint(directory, report)
	shutil.rmtree(directory)
	return report["host_checks"][0]["pass"]

HINT = "...\n" + ce_test.KDL_KEEP_HINT + "\n(or Alt+SysRq+B...\nkdebug> "
expect("crashlog: closing lines and Alt+SysRq+B pass", kdl_hint([
	{"answered": True, "answer": "reboot", "text": HINT},
	{"answered": True, "answer": "alt-sysrq-b", "text": HINT}]))
expect("crashlog: an entry without the closing lines fails", not kdl_hint([
	{"answered": True, "answer": "reboot", "text": HINT},
	{"answered": True, "answer": "alt-sysrq-b", "text": "kdebug> "}]))
expect("crashlog: no entry answered with Alt+SysRq+B fails", not kdl_hint([
	{"answered": True, "answer": "reboot", "text": HINT},
	{"answered": True, "answer": "reboot", "text": HINT}]))
expect("crashlog: no debugger entries fail", not kdl_hint([]))


# The revision (F-59): build/scripts/determine_haiku_revision in a scratch
# repository with an hrev tag; build-handover-image --check-only there.
def revision_checks():
	import subprocess
	top = os.path.dirname(os.path.dirname(os.path.dirname(
		os.path.dirname(os.path.abspath(__file__)))))
	script = os.path.join(top, "build", "scripts", "determine_haiku_revision")
	handover = os.path.join(top, "3rdparty", "ce", "build",
		"build-handover-image")
	repo = tempfile.mkdtemp()
	# the build output, outside the repository (as generated.* is ignored)
	outDir = tempfile.mkdtemp()
	out = os.path.join(outDir, "haiku-revision")
	env = dict(os.environ, GIT_AUTHOR_NAME="t", GIT_AUTHOR_EMAIL="t@t",
		GIT_COMMITTER_NAME="t", GIT_COMMITTER_EMAIL="t@t",
		GIT_AUTHOR_DATE="2026-11-12T10:00:00", GIT_COMMITTER_DATE=
			"2026-11-12T10:00:00")

	def git(*words):
		subprocess.run(["git", "-C", repo] + list(words), env=env,
			check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

	def revision():
		subprocess.run(["sh", script, repo, out], env=env,
			stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
		with open(out) as revisionFile:
			return revisionFile.read().strip()

	def handover_ok():
		return subprocess.run(["sh", handover, "--check-only"], cwd=repo,
			env=env, stdout=subprocess.DEVNULL,
			stderr=subprocess.DEVNULL).returncode == 0

	git("init", "-q")
	with open(os.path.join(repo, "file"), "w") as f:
		f.write("1\n")
	git("add", "file")
	git("commit", "-q", "-m", "base")
	git("tag", "hrev100")
	with open(os.path.join(repo, "file"), "w") as f:
		f.write("2\n")
	git("commit", "-q", "-a", "-m", "renga")
	commit = subprocess.run(["git", "-C", repo, "rev-parse", "--short=8",
		"HEAD"], capture_output=True, text=True).stdout.strip()

	clean = revision()
	expect("revision: names the commit and its date", clean
		== "hrev100+1 (Renga %s 2026-11-12)" % commit, clean)
	expect("revision handover: a clean tree passes", handover_ok())
	with open(os.path.join(repo, "file"), "w") as f:
		f.write("3\n")
	modified = revision()
	expect("revision: a modified tree says so (same HEAD, cache dropped)",
		modified.endswith(", modified)"), modified)
	expect("revision handover: a modified tree is refused", not handover_ok())
	git("checkout", "-q", "file")
	again = revision()
	expect("revision: clean again, the cache follows", again == clean, again)
	with open(os.path.join(repo, "untracked"), "w") as f:
		f.write("x\n")
	expect("revision handover: an untracked file is refused",
		not handover_ok())
	shutil.rmtree(repo)
	shutil.rmtree(outDir)

try:
	revision_checks()
except (OSError, Exception) as error:
	expect("revision checks ran", False, str(error))


def linuxkpi_clamp(serial):
	directory = tempfile.mkdtemp()
	with open(os.path.join(directory, "serial.log"), "w") as serialFile:
		serialFile.write(serial)
	report = {}
	ce_test.check_linuxkpi(directory, report)
	check = [c for c in report["host_checks"]
		if c["name"] == "linuxkpi.edu_no_clamp"][0]
	return check["pass"], check["detail"]

passed, detail = linuxkpi_clamp("KERN: lkpi_pcitest: edu: done PASS\r\n")
expect("linuxkpi: no clamped DMA address passes", passed, detail)
passed, detail = linuxkpi_clamp("KERN: edu: dma_map_bounce PASS\r\n"
	"EDU: clamping DMA 0x0000000035a1f000 to 0x0000000005a1f000!\r\n")
expect("linuxkpi: a clamped DMA address fails", not passed, detail)

# #pragma mark - harness memory, resume and watchdog (batch 13)

# The harness's own memory over a long run: batch 12's renga-raw runs ended
# with ce-test.py killed by the host's memory cgroup at 6.2 GB, because the
# analysis unpacked the hour-long recordings (600 MB sdl-out.raw) into
# tuples of Python ints. Recordings of RSS_SECONDS of tones each must be
# analysed in under RSS_LIMIT_MB; the old reader took about 1.5 GB for
# these (shown failing on the old code in the batch 13 PR) and the limit
# grows with nothing but the mapped files.
RSS_SECONDS = 300
RSS_LIMIT_MB = 512


def long_recordings(directory, seconds):
	second = b"".join(struct.pack("<hh",
		int(12000 * math.sin(2 * math.pi * 1500 * i / RATE)),
		int(12000 * math.sin(2 * math.pi * 2500 * i / RATE)))
		for i in range(RATE))
	header = b"RIFF" + struct.pack("<I", 0) + b"WAVE" + b"fmt " \
		+ struct.pack("<IHHIIHH", 16, 1, 2, RATE, RATE * 4, 4, 16) \
		+ b"data" + struct.pack("<I", 0)
	with open(os.path.join(directory, "audio.wav"), "wb") as wavFile:
		wavFile.write(header)
		for _ in range(seconds):
			wavFile.write(second)
	with open(os.path.join(directory, "sdl-out.raw"), "wb") as rawFile:
		for _ in range(seconds):
			rawFile.write(second)


def analysis_peak_rss(harness_path, directory):
	result = subprocess.run([sys.executable, os.path.abspath(__file__),
		"--rss-child", harness_path, directory], capture_output=True,
		text=True, timeout=1200)
	for line in result.stdout.splitlines():
		if line.startswith("peak_rss_mb "):
			return float(line.split()[1]), ""
	return None, (result.stderr or result.stdout)[-300:]


directory = tempfile.mkdtemp()
try:
	long_recordings(directory, RSS_SECONDS)
	peak, error = analysis_peak_rss(os.path.join(HERE, "ce-test.py"),
		directory)
	expect("harness memory: %d s recordings analysed in under %d MB"
		% (RSS_SECONDS, RSS_LIMIT_MB), peak is not None
		and peak < RSS_LIMIT_MB, "peak %s MB %s" % (peak, error))
finally:
	shutil.rmtree(directory)
peak = ce_test.peak_rss_mb()
check = ce_test.harness_memory_check()
expect("harness memory: the run's own peak check passes under the limit",
	check["pass"] and check["name"] == "harness.peak_rss", check["detail"])
saved = ce_test.HARNESS_RSS_LIMIT_MB
ce_test.HARNESS_RSS_LIMIT_MB = 1
expect("harness memory: a peak over the limit fails",
	not ce_test.harness_memory_check()["pass"])
ce_test.HARNESS_RSS_LIMIT_MB = saved


# Restart-safe runs: SerialReader records each finished test program with
# its serial line count; a run killed half-way and resumed is analysed from
# both boots' logs (each part cut after its last finished program) to the
# same checks as a run that was never interrupted.
import io


class FakeQemu:
	def __init__(self, data):
		self.stdout = io.BufferedReader(io.BytesIO(data))
		self.stdin = io.BytesIO()


def program(name, checks, finish=True):
	lines = ["CE-INFO running %s" % name,
		"CE-SUITE %s START" % name.replace("_test", "")]
	for check, passed in checks:
		lines.append("CE-TEST %s %s detail" % (check,
			"PASS" if passed else "FAIL"))
	if finish:
		lines += ["CE-SUITE %s DONE failures=%d" % (name.replace("_test", ""),
			sum(1 for _, p in checks if not p)),
			"CE-INFO %s exited with 0" % name]
	return lines


def serial(lines):
	return ("\r\n".join(lines) + "\r\n").encode()


def feed(directory, data):
	progress = ce_test.Progress(directory)
	progress.start_part()
	reader = ce_test.SerialReader(FakeQemu(data),
		os.path.join(directory, "serial.log"), progress=progress)
	reader.run()
	return progress


START = ["CE-HARNESS START Haiku", "noise"]
alpha = program("alpha_test", [("alpha.one", True), ("alpha.two", True)])
beta = program("beta_test", [("beta.one", True)])
gamma = program("gamma_test", [("gamma.one", True), ("gamma.two", True)])
names = ["alpha_test", "beta_test", "gamma_test"]

whole = tempfile.mkdtemp()
progress = feed(whole, serial(START + alpha + beta + gamma
	+ ["CE-HARNESS END"]))
expect("resume: every finished program is recorded, then the runner's end",
	progress.finished() == names and progress.complete(),
	str(progress.data))
reloaded = ce_test.Progress(whole)
expect("resume: progress.json is on disk after each program",
	reloaded.finished() == names, str(reloaded.data))
whole_report = {"installed_tests": names, "selected_tests": []}
ce_test.parse_serial(whole, whole_report)

resumed = tempfile.mkdtemp()
# the first boot: alpha finished, beta half-way when the host restarted
progress = feed(resumed, serial(START + alpha + program("beta_test",
	[("beta.one", False)], finish=False)))
expect("resume: a killed boot records only what finished",
	progress.finished() == ["alpha_test"] and not progress.complete(),
	str(progress.data))
part = os.path.join(resumed, "part-1")
os.makedirs(part)
for name in ("serial.log", "serial.timed.log"):
	os.replace(os.path.join(resumed, name), os.path.join(part, name))
progress.parts()[-1]["dir"] = "part-1"
progress._save()
# the second boot runs what was left
progress = ce_test.Progress(resumed)
progress.start_part()
reader = ce_test.SerialReader(FakeQemu(serial(START + beta + gamma
	+ ["CE-HARNESS END"])), os.path.join(resumed, "serial.log"),
	progress=progress)
reader.run()
parts = [(part, progress.parts()[0]["finished"][-1]["lines"])]
resumed_report = {"installed_tests": names, "selected_tests": []}
ce_test.parse_serial(resumed, resumed_report, parts)


def counts(report):
	tests = report["tests"]
	return (len(tests), sum(1 for t in tests if t["pass"]),
		sorted(t["name"] for t in tests))


expect("resume: a resumed run has the same checks and counts as a whole one",
	counts(resumed_report) == counts(whole_report),
	"%s vs %s" % (counts(resumed_report)[:2], counts(whole_report)[:2]))
ran = [t for t in resumed_report["tests"] if t["name"] == "harness.tests_ran"]
expect("resume: all programs count as run across the two boots",
	ran and ran[0]["pass"], ran and ran[0]["detail"])
expect("resume: the killed boot's unfinished check is not counted",
	not any(t["name"] == "beta.one" and not t["pass"]
		for t in resumed_report["tests"]))
shutil.rmtree(whole)
shutil.rmtree(resumed)


# batch 13, UEFI sweep leg: the runner's "running" line printed in the
# middle of package_daemon's line still counts (harness.tests_ran)
interleaved = tempfile.mkdtemp()
lines = ["[   1.000] CE-HARNESS START Haiku",
	"[   2.000] package_daemon: [214100813:    60] CE-INFO running alpha_test",
	"[   3.000] CE-INFO alpha_test exited with 0",
	"[   4.000] CE-HARNESS END"]
with open(os.path.join(interleaved, "serial.timed.log"), "w") as timedFile:
	timedFile.write("\r\n".join(lines) + "\r\n")
with open(os.path.join(interleaved, "serial.log"), "w") as serialFile:
	serialFile.write("\r\n".join(l[11:] for l in lines) + "\r\n")
interleaved_report = {"installed_tests": ["alpha_test"], "selected_tests": []}
ce_test.parse_serial(interleaved, interleaved_report)
ran = [t for t in interleaved_report["tests"]
	if t["name"] == "harness.tests_ran"]
expect("timing: a runner line in the middle of another program's counts",
	ran and ran[0]["pass"], ran and ran[0]["detail"])
progress = feed(interleaved, ("package_daemon: x CE-INFO alpha_test exited "
	"with 0\r\nfoo CE-HARNESS END\r\n").encode())
expect("resume: a finished program printed mid-line is recorded",
	progress.finished() == ["alpha_test"] and progress.complete(),
	str(progress.data))
shutil.rmtree(interleaved)


# A program that exits with a failure status and printed no check fails
# the run (harness.programs_reported, 20261218-125950: a program that could
# not be loaded passed); one that printed its failed checks, or exited
# with 0 and no check, does not.
def programs_reported(programs):
	directory = tempfile.mkdtemp()
	lines = ["[   1.000] CE-HARNESS START Haiku"]
	stamp = 2
	for name, checks, status in programs:
		lines.append("[%4d.000] CE-INFO running %s" % (stamp, name))
		for check in checks:
			lines.append("[%4d.100] CE-TEST %s" % (stamp, check))
		lines.append("[%4d.500] CE-INFO %s exited with %d"
			% (stamp, name, status))
		stamp += 1
	lines.append("[%4d.000] CE-HARNESS END" % stamp)
	with open(os.path.join(directory, "serial.timed.log"), "w") as f:
		f.write("\r\n".join(lines) + "\r\n")
	with open(os.path.join(directory, "serial.log"), "w") as f:
		f.write("\r\n".join(l[11:] for l in lines) + "\r\n")
	report = {"installed_tests": [p[0] for p in programs],
		"selected_tests": []}
	ce_test.parse_serial(directory, report)
	shutil.rmtree(directory)
	found = [t for t in report["tests"]
		if t["name"] == "harness.programs_reported"]
	return found[0] if found else None

check = programs_reported([("loaded_test", ["a.one PASS ok"], 0),
	("unloadable_test", [], 3)])
expect("programs_reported: a failure status and no check fails",
	check is not None and not check["pass"]
	and "unloadable_test (exit status 3)" in check["detail"],
	check and check["detail"])
check = programs_reported([("failing_test", ["b.one FAIL no"], 1),
	("empty_test", [], 0)])
expect("programs_reported: failed checks, or none with status 0, pass",
	check is not None and check["pass"], check and check["detail"])
check = programs_reported([("mixed_test", ["package_daemon: x CE-TEST "
	"c.one FAIL no"], 1)])
expect("programs_reported: a check printed mid-line counts",
	check is not None and check["pass"], check and check["detail"])


# batch 13: every runner marker printed in the middle of another line
# counts once (sweep: "wlan: CE-TEST wlan_reload.attached ..."), a
# "KERN: " syslog echo does not, and an exact repeat is not counted twice
midline = tempfile.mkdtemp()
with open(os.path.join(midline, "serial.log"), "w") as serialFile:
	serialFile.write("CE-SUITE alpha START\r\n"
		"wlan: CE-TEST alpha.one PASS detail\r\n"
		"KERN: CE-TEST alpha.echo FAIL a syslog echo\r\n"
		"CE-TEST alpha.two FAIL broken\r\n"
		"syslog: CE-TEST alpha.two FAIL broken\r\n"
		"etherpci: init_driver CE-SUITE alpha DONE failures=1\r\n")
midline_report = {}
ce_test.parse_serial(midline, midline_report)
names = sorted(t["name"] for t in midline_report["tests"]
	if t["name"].startswith("alpha."))
expect("markers: mid-line checks count once, KERN: echoes not at all",
	names == ["alpha.one", "alpha.two"]
		and midline_report["suites"].get("alpha") == ["START",
			"DONE failures=1"], "%s %s" % (names, midline_report["suites"]))
shutil.rmtree(midline)


# batch 21 (M-15 item 4): CE-METRIC lines are numbers, not checks; a
# mid-line one counts once, an exact repeat not twice, a malformed one not
metrics_dir = tempfile.mkdtemp()
with open(os.path.join(metrics_dir, "serial.log"), "w") as serialFile:
	serialFile.write("CE-SUITE desk START\r\n"
		"CE-METRIC desk.idle_cpu 1.25 %\r\n"
		"wlan: CE-METRIC desk.memory 412 MiB\r\n"
		"syslog: CE-METRIC desk.memory 412 MiB\r\n"
		"CE-METRIC desk.count 7\r\n"
		"CE-METRIC desk.bad abc ms\r\n"
		"CE-TEST desk.ok PASS\r\n"
		"CE-SUITE desk DONE failures=0\r\n")
metrics_report = {}
ce_test.parse_serial(metrics_dir, metrics_report)
expect("metrics: parsed with value and unit, never as checks",
	metrics_report["metrics"] == [
		{"name": "desk.idle_cpu", "value": 1.25, "unit": "%"},
		{"name": "desk.memory", "value": 412.0, "unit": "MiB"},
		{"name": "desk.count", "value": 7.0, "unit": ""}]
	and not any(t["name"].startswith("desk.") and t["name"] != "desk.ok"
		for t in metrics_report["tests"]),
	metrics_report.get("metrics"))
shutil.rmtree(metrics_dir)
hostline = tempfile.mkdtemp()
reader = ce_test.SerialReader(FakeQemu(b"usb_hid: x CE-HOST screenshot "
	b"probe_one\r\n"), os.path.join(hostline, "serial.log"))
reader.run()
expect("markers: a CE-HOST request printed mid-line is carried out",
	[r["request"] for r in reader.host_requests] == ["screenshot probe_one"],
	str(reader.host_requests))
shutil.rmtree(hostline)


# The guest syslog after a failed program (infra/guest-syslog): the runner
# prints the tail of /var/log/syslog between CE-SYSLOG-BEGIN/END with every
# line prefixed "| "; the host writes it to guest-syslog.log and counts no
# marker inside the block (a syslog line can say anything, also a check).
# Known bad: before the piece, the fake checks inside were counted.
sysdir = tempfile.mkdtemp()
with open(os.path.join(sysdir, "serial.log"), "w") as serialFile:
	serialFile.write("CE-HARNESS START x\r\n"
		"CE-INFO running beta_test\r\n"
		"CE-SUITE beta START\r\n"
		"CE-TEST beta.one FAIL broken\r\n"
		"CE-SUITE beta DONE failures=1\r\n"
		"CE-INFO beta_test exited with 1\r\n"
		"CE-SYSLOG-BEGIN beta_test status=1\r\n"
		"| input_server: lost the keyboard\r\n"
		"| daemon: CE-TEST fake.inside PASS in the syslog\r\n"
		"| CE-INFO running fake_test\r\n"
		"| CE-SYSLOG-END fake_test\r\n"
		"| CE-TEST fake.second FAIL\r\n"
		"CE-SYSLOG-END beta_test\r\n"
		"CE-INFO running gamma_test\r\n"
		"CE-TEST gamma.one PASS fine\r\n"
		"CE-INFO gamma_test exited with 0\r\n"
		"CE-SYSLOG-BEGIN cut_test status=137\r\n"
		"| the guest died here CE-TEST fake.cut PASS\r\n"
		"CE-HARNESS START again\r\n"
		"CE-TEST delta.one PASS after the cut block\r\n")
sys_report = {}
ce_test.parse_serial(sysdir, sys_report)
sys_names = sorted(t["name"] for t in sys_report["tests"]
	if not t["name"].startswith(("harness.", "driver.")))
expect("syslog block: no check inside it is counted",
	sys_names == ["beta.one", "delta.one", "gamma.one"], str(sys_names))
sys_path = os.path.join(sysdir, "guest-syslog.log")
sys_text = open(sys_path).read() if os.path.exists(sys_path) else ""
expect("syslog block: extracted to guest-syslog.log under the test's name",
	sys_text.startswith("=== beta_test status=1 ===\ninput_server: lost the "
		"keyboard\ndaemon: CE-TEST fake.inside PASS in the syslog\n")
		and "=== cut_test status=137 ===\n" in sys_text
		and "delta.one" not in sys_text, repr(sys_text))
ce_test.parse_serial(sysdir, {})
sys_again = open(sys_path).read() if os.path.exists(sys_path) else ""
expect("syslog block: a second analysis does not repeat the blocks",
	sys_again == sys_text and sys_text != "")
shutil.rmtree(sysdir)

# Review of PR 107: the syslog holds the runner's own output as "KERN: ..."
# lines, which the dump replays as "| KERN: CE-HOST ..."; the live reader
# must not carry the request out a second time.
replay = tempfile.mkdtemp()
reader = ce_test.SerialReader(FakeQemu(b"CE-SYSLOG-BEGIN x_test status=1\r\n"
	b"| KERN: CE-HOST screenshot syslogprobe\r\n"
	b"| foo CE-SYSLOG-BEGIN y_test status=1\r\n"
	b"CE-SYSLOG-END x_test\r\n"), os.path.join(replay, "serial.log"))
reader.run()
expect("syslog block: a replayed CE-HOST request is not carried out again",
	reader.host_requests == [], str(reader.host_requests))
shutil.rmtree(replay)

# Only the "| " lines are the syslog: a real check, a kernel PANIC and the
# runner's end printed inside the block's span stay in normal parsing, a
# marker printed mid-line is recognised, and a BEGIN inside a "| " line is
# not one.
mix = tempfile.mkdtemp()
with open(os.path.join(mix, "serial.log"), "w") as serialFile:
	serialFile.write("CE-HARNESS START x\r\n"
		"CE-SYSLOG-BEGIN a_test status=1\r\n"
		"| line one\r\n"
		"| x CE-SYSLOG-BEGIN fake_test status=1\r\n"
		"CE-TEST real.during PASS printed between dump lines\r\n"
		"PANIC: real panic inside the span\r\n"
		"| CE-TEST fake.inside PASS\r\n"
		"usb_hid: CE-SYSLOG-END a_test\r\n"
		"CE-TEST real.after PASS\r\n"
		"CE-SYSLOG-BEGIN b_test status=1\r\n"
		"| line two\r\n"
		"CE-HARNESS END\r\n")
mix_report = {}
ce_test.parse_serial(mix, mix_report)
mix_names = sorted(t["name"] for t in mix_report["tests"]
	if not t["name"].startswith(("harness.", "driver.")))
mix_text = open(os.path.join(mix, "guest-syslog.log")).read()
expect("syslog block: a real check inside the span and after a mid-line "
	"END counts, a check in a '| ' line does not",
	mix_names == ["real.after", "real.during"], str(mix_names))
expect("syslog block: a PANIC: line inside the span is still a problem",
	any("real panic" in line for line in mix_report["problems"]),
	str(mix_report["problems"]))
expect("syslog block: mid-line END, a '| ' BEGIN and an unfinished block",
	mix_text == "=== a_test status=1 ===\nline one\nx CE-SYSLOG-BEGIN "
		"fake_test status=1\nCE-TEST fake.inside PASS\n"
		"=== b_test status=1 ===\nline two\n", repr(mix_text))
shutil.rmtree(mix)

# runner.sh's dump_guest_syslog, run on the host with a syslog of 300 lines:
# the last 200 come out prefixed, between the markers.
with open(os.path.join(HERE, "guest", "runner.sh")) as runnerFile:
	runner = runnerFile.read()
function = runner[runner.index("# syslog: begin"):runner.index("# syslog: end")]
directory = tempfile.mkdtemp()
script = os.path.join(directory, "syslog.sh")
fake_syslog = os.path.join(directory, "syslog")
with open(script, "w") as scriptFile:
	scriptFile.write(function.replace("/var/log/syslog", fake_syslog)
		+ 'i=1; while [ $i -le 300 ]; do echo "line $i"; i=$((i+1)); done > '
		+ fake_syslog + '\nprintf "KERN: CE-HOST echo\\nlast without newline" >> '
		+ fake_syslog + '\ndump_guest_syslog input_test 1\n')
result = subprocess.run(["sh", script], capture_output=True, text=True)
out_lines = result.stdout.splitlines()
expect("syslog block: the runner prints the last 200 userland lines (no "
	"KERN: echo), the unterminated last one too, prefixed, between markers",
	len(out_lines) == 202 and out_lines[0] == "CE-SYSLOG-BEGIN input_test "
		"status=1" and out_lines[1] == "| line 102"
		and out_lines[-2] == "| last without newline"
		and "KERN" not in result.stdout
		and out_lines[-1] == "CE-SYSLOG-END input_test", repr(out_lines[:2]
		+ out_lines[-2:]))
shutil.rmtree(directory)


# The guest runner's per-program watchdog, run on the host: the function
# between runner.sh's "watchdog" markers, with a program that hangs and
# one that finishes.
with open(os.path.join(HERE, "guest", "runner.sh")) as runnerFile:
	runner = runnerFile.read()
function = runner[runner.index("# watchdog: begin"):
	runner.index("# watchdog: end")]
directory = tempfile.mkdtemp()
script = os.path.join(directory, "watchdog.sh")
with open(script, "w") as scriptFile:
	scriptFile.write("suite_timeout=5\n" + function + """
printf '#!/bin/sh\\nexec sleep 600\\n' > "$1/hang_test"
printf '#!/bin/sh\\nkill -INT $$\\necho survived\\n' > "$1/sigint_test"
chmod +x "$1/sigint_test"
run_watched "$1/sigint_test"
echo "sigint_test exited with $?"
printf '#!/bin/sh\\necho CE-TEST quick.one PASS\\nexit 3\\n' > "$1/quick_test"
chmod +x "$1/hang_test" "$1/quick_test"
run_watched "$1/hang_test"
echo "hang_test exited with $?"
run_watched "$1/quick_test"
echo "quick_test exited with $?"
""")
import time as _time
began = _time.time()
try:
	result = subprocess.run(["sh", script, directory], capture_output=True,
		text=True, timeout=60)
	output = result.stdout
except subprocess.TimeoutExpired:
	output = "timed out"
took = _time.time() - began
expect("watchdog: a hung program is killed and reported as a failed check",
	"CE-TEST harness.watchdog.hang_test FAIL still running after 5s, killed"
		in output and "hang_test exited with 137" in output and took < 30,
	"%.0f s: %r" % (took, output[-300:]))
expect("watchdog: the program gets SIGINT as usual (not ignored)",
	"sigint_test exited with 130" in output and "survived" not in output,
	repr(output[-300:]))
expect("watchdog: a program that ends keeps its exit status and no report",
	"quick_test exited with 3" in output
		and "watchdog.quick_test" not in output, repr(output[-300:]))
shutil.rmtree(directory)

# infra/runner-crash-report: the runner's supervisor (guest/supervise.sh),
# run on the host. Known bad: a runner that dies of SIGSEGV is reported as
# harness.runner_crashed with the newest bash crash report and
# "CE-HARNESS END"; known good: a runner that reaches its end (writes the
# done file) leaves no report.
directory = tempfile.mkdtemp()
crashes = os.path.join(directory, "crash")
os.mkdir(crashes)
# The runner's own report is the older one; a newer report of another bash
# (a subshell or another script) must not be taken for it (PR #115 review,
# point 6: the report is chosen by the runner's team, not by ls -t).
with open(os.path.join(crashes, "app-bash-2026-12-04_23-46-50.txt"), "w") \
		as reportFile:
	reportFile.write("team: 1\nfault address: 0xbad (read)\n")
os.utime(os.path.join(crashes, "app-bash-2026-12-04_23-46-50.txt"),
	(_time.time() + 60, _time.time() + 60))
supervisor = os.path.join(HERE, "guest", "supervise.sh")
def supervise(runner_body):
	runner = os.path.join(directory, "runner.sh")
	with open(runner, "w") as runnerFile:
		runnerFile.write(runner_body)
	env = dict(os.environ, CE_RUNNER=runner,
		CE_RUNNER_DONE=os.path.join(directory, "done"),
		CE_CRASH_DIR=crashes, CE_SUPERVISE_NO_SHUTDOWN="1")
	result = subprocess.run(["sh", supervisor], capture_output=True,
		text=True, timeout=60, env=env)
	return result.returncode, result.stdout
# (the fake runner writes its team as runner.sh does)
status, output = supervise("echo $$ > \"$CE_RUNNER_DONE.team\"\n"
	"echo CE-INFO running x_test\n"
	"printf 'team: %s\\nfault address: 0xdeadbeef (write)\\n' $$ "
		"> \"$CE_CRASH_DIR/app-bash-2026-12-04_23-46-46.txt\"\n"
	"kill -SEGV $$\n")
expect("supervisor: a runner killed by a signal is reported with its crash "
	"report",
	status == 1 and "CE-TEST harness.supervisor_canary PASS" in output and "CE-TEST harness.runner_crashed FAIL the runner ended "
		"with signal 11 before CE-HARNESS END" in output
		and "| fault address: 0xdeadbeef (write)" in output
		and "0xbad" not in output
		and output.rstrip().endswith("CE-HARNESS END"), repr(output[-400:]))
with open(os.path.join(HERE, "guest", "runner.sh")) as runnerFile:
	runnerText = runnerFile.read()
expect("supervisor: it names its team, the runner names its own and writes "
	"it for the supervisor",
	re.search(r"^CE-INFO supervisor team \d+$", output, re.M) is not None
		and 'echo "CE-INFO runner team $$"' in runnerText
		and 'echo "$$" > "${CE_RUNNER_DONE:-/tmp/ce-runner-ended}.team"'
			in runnerText, repr(output[:300]))
# A report of the runner's team that is older than the runner (a team id
# of an earlier boot) is not its report (review of #115, low).
status, output = supervise("echo $$ > \"$CE_RUNNER_DONE.team\"\n"
	"printf 'team: %s\\nfault address: 0xold (read)\\n' $$ "
		"> \"$CE_CRASH_DIR/app-bash-2000-01-01_00-00-00.txt\"\n"
	"touch -t 200001010000 \"$CE_CRASH_DIR/app-bash-2000-01-01_00-00-00.txt\"\n"
	"kill -SEGV $$\n")
expect("supervisor: a report older than the runner's team mark is not shown",
	status == 1 and "0xold" not in output
		and "CE-INFO runner crash report: none" in output,
	repr(output[-400:]))
os.unlink(os.path.join(crashes, "app-bash-2000-01-01_00-00-00.txt"))
status, output = supervise("sh -c 'kill -INT $$; echo sigint-ignored'\n"
	': > "$CE_RUNNER_DONE"\necho CE-HARNESS END\n')
expect("supervisor: a runner that reaches its end leaves no report",
	status == 0 and "runner_crashed" not in output, repr(output[-300:]))
# The runner and its test programs get SIGINT as usual: a shell's
# background command would have it ignored, inherited by every test
# (renguin.dyn.sys_*'s sigint_read failed so with 6c071973c9).
expect("supervisor: the runner's programs do not ignore SIGINT",
	"sigint-ignored" not in output, repr(output[-300:]))
shutil.rmtree(directory)

# infra/runner-crash-report, host side: debug_server's "Killing team" line
# for the runner without the supervisor's report is still a failed check
# (known bad); with the supervisor's own check there is one check, not two;
# a run without the line has none (known good).
def runner_crash_checks(lines):
	directory = tempfile.mkdtemp()
	with open(os.path.join(directory, "serial.log"), "w") as serialFile:
		serialFile.write("\r\n".join(lines) + "\r\n")
	with open(os.path.join(directory, "serial.timed.log"), "w") as timedFile:
		timedFile.write("\r\n".join("[   1.000] " + l for l in lines) + "\r\n")
	report = {"installed_tests": [], "selected_tests": []}
	ce_test.parse_serial(directory, report)
	shutil.rmtree(directory)
	return [t for t in report["tests"] if t["name"] == "harness.runner_crashed"]
killedLine = ("debug_server: Killing team 78 (/boot/system/bin/sh "
	"/boot/system/non-packaged/data/ce-harness/r)")
# The runner and its supervisor name their teams (PR #115 review, point 1):
# only a kill of one of these is the runner's crash.
teamLines = ["CE-INFO supervisor team 77", "CE-INFO runner team 78"]
found = runner_crash_checks(["CE-HARNESS START Haiku"] + teamLines + [
	"CE-SUITE renguin DONE failures=2",
	"debug_server: Thread 78 entered the debugger: Segment violation",
	killedLine])
expect("runner crash: debug_server's kill of the runner is a failed check",
	len(found) == 1 and not found[0]["pass"], repr(found))
found = runner_crash_checks(["CE-HARNESS START Haiku"] + teamLines + [
	killedLine,
	"CE-TEST harness.runner_crashed FAIL the runner ended with signal 9 "
		"before CE-HARNESS END", "CE-HARNESS END"])
expect("runner crash: the supervisor's report is the one check",
	len(found) == 1 and "signal 9" in found[0]["detail"], repr(found))
found = runner_crash_checks(["CE-HARNESS START Haiku",
	"CE-INFO runner team 116",
	"debug_server: Killing team 116 (/bin/sh "
		"/boot/system/non-packaged/data/ce-harness/runner.sh)"])
expect("runner crash: the kill line as the supervisor starts the runner",
	len(found) == 1 and not found[0]["pass"], repr(found))
# A subshell of the runner ($(...), "tail | while", the watcher) has the
# runner's command line (fork keeps the arguments): its crash is not the
# runner's (review point 1).
found = runner_crash_checks(["CE-HARNESS START Haiku"] + teamLines + [
	"debug_server: Killing team 412 (/bin/sh "
		"/boot/system/non-packaged/data/ce-harness/runner.sh)",
	"CE-HARNESS END"])
expect("runner crash: a crashed subshell with the runner's command line is "
	"not the runner", found == [], repr(found))
# A kill line quoted from a syslog dump ("| KERN: ...", the previous boot's
# log of #107) is not this run's (review point 2).
found = runner_crash_checks(["CE-HARNESS START Haiku"] + teamLines + [
	"| KERN: debug_server: Killing team 78 (/boot/system/bin/sh "
		"/boot/system/non-packaged/data/ce-harness/r)",
	"KERN: debug_server: Killing team 78 (/boot/system/bin/sh "
		"/boot/system/non-packaged/data/ce-harness/r)",
	"CE-HARNESS END"])
expect("runner crash: a quoted syslog line is not a kill of this run",
	found == [], repr(found))
# A boot after a restart (crashlog's phases) numbers its teams anew: the
# runner team of the boot before is not this boot's runner (review of
# #115, low: the team set is cleared at each CE-HARNESS START).
found = runner_crash_checks(["CE-HARNESS START Haiku"] + teamLines + [
	"CE-INFO crash phase 1", "CE-HARNESS START Haiku",
	"CE-INFO supervisor team 81", "CE-INFO runner team 118",
	"debug_server: Killing team 78 (/boot/system/apps/WebPositive)",
	"CE-HARNESS END"])
expect("runner crash: a team of the boot before is not this boot's runner",
	found == [], repr(found))
teams = getattr(ce_test, "runner_teams_after_start", None)
seen = set()
if teams is not None:
	seen = teams("CE-HARNESS START a\nCE-INFO runner team 78\n", seen)
	seen = teams("CE-HARNESS START b\nCE-INFO runner team 118\n", seen)
expect("runner crash: the serial reader forgets the teams at a new start",
	seen == {"118"}, repr(seen))
# Review of #124, 1: a start line quoted from a syslog dump ("| KERN: ...")
# does not begin a new boot
seen = set()
if teams is not None:
	seen = teams("CE-INFO runner team 78\n| KERN: CE-HARNESS START x\n",
		set())
expect("runner crash: a quoted start line keeps the teams", seen == {"78"},
	repr(seen))
# Review of #124, 2: the live reader's window still holds the boot before;
# a team id of the new boot does not apply to it
killed = ce_test.runner_killed_team("CE-INFO runner team 77\n"
	"debug_server: Killing team 118 (/boot/system/apps/WebPositive)\n"
	"CE-HARNESS START b\nCE-INFO runner team 118\n", {"118"})
expect("runner crash: a new boot's team does not match the old boot's kill",
	killed is None, repr(killed))
found = runner_crash_checks(["CE-HARNESS START Haiku",
	"debug_server: Killing team 412 (/boot/system/apps/WebPositive)",
	"CE-HARNESS END"])
expect("runner crash: another team killed by debug_server is not the runner",
	found == [], repr(found))

# infra/runner-crash-report: the runner's canary (the functions between
# runner.sh's "canary" markers), on the host: unchanged, no report; a
# changed byte, one failed check (and only one).
function = runner[runner.index("# canary: begin"):
	runner.index("# canary: end")]
directory = tempfile.mkdtemp()
script = os.path.join(directory, "canary.sh")
with open(script, "w") as scriptFile:
	scriptFile.write(function + """
canary_init
printf 'first %.1s\n' "$canary"
canary_check first_test
printf 'rewritten %.1s\n' "$canary"
canary_check first_and_a_half
canary="${canary%?}x"
canary_check second_test
canary_check third_test
echo done
""")
result = subprocess.run(["sh", script], capture_output=True, text=True,
	timeout=120)
output = result.stdout
expect("canary: unchanged memory gives no report, a changed byte one",
	"first_test" not in output and output.count("harness.runner_canary") == 1
		and "CE-TEST harness.runner_canary FAIL after second_test" in output
		and output.rstrip().endswith("done"), repr(output[-300:]))
# Review point 3: every check rewrites the canary with another pattern (so
# its pages take a copy-on-write fault after each fork), and the next check
# still passes.
first = re.search(r"^first (.)$", output, re.M)
rewritten = re.search(r"^rewritten (.)$", output, re.M)
expect("canary: a check rewrites the canary with a new pattern",
	first is not None and rewritten is not None
		and first.group(1) != rewritten.group(1)
		and "first_and_a_half" not in output, repr(output[:300]))
shutil.rmtree(directory)

# Command-line errors exit USAGE_EXIT_STATUS, not argparse's 2, which is
# also "partial run, selection passed" (batch 14: renga-test read an
# unknown test name as a passed selection). Known bad: the plain argparse
# parser exits 2.
def usage_exit_status(parserClass):
	parser = parserClass(prog="ce-test.py")
	parser.add_argument("--only")
	saved = sys.stderr
	sys.stderr = io.StringIO()
	try:
		parser.parse_args(["--no-such-option"])
	except SystemExit as error:
		return error.code
	finally:
		sys.stderr = saved
	return None

expect("usage: an unknown option exits 64, not 2",
	usage_exit_status(ce_test.HarnessArgumentParser) == 64,
	str(usage_exit_status(ce_test.HarnessArgumentParser)))
expect("usage: plain argparse would exit 2 (known bad)",
	usage_exit_status(argparse.ArgumentParser) == 2,
	str(usage_exit_status(argparse.ArgumentParser)))

# harness.esp_loader (batch 14): before a UEFI boot the harness reads the
# image's EFI system partition and fails at once when EFI/BOOT/BOOTX64.EFI
# is missing, empty or not a PE image. Known bad: the 0-byte loader a build
# put in haiku-minimum-anyboot.iso on 2026-11-28.
def esp_disk(loader, partition_type=0xef, name=b"BOOTX64 EFI"):
	"""An MBR disk with one FAT12 partition holding EFI/BOOT/<name>, the
	layout fat_shell gives the ESP (a volume label, short names after
	long-name entries)."""
	sector = 512
	reserved, fat_sectors, root_entries, total = 1, 1, 16, 64
	boot = bytearray(sector)
	boot[0:3] = b"\xeb\x3c\x90"
	struct.pack_into("<HBHBHHBH", boot, 11, sector, 1, reserved, 2,
		root_entries, total, 0xf8, fat_sectors)
	boot[510:512] = b"\x55\xaa"
	data = reserved + 2 * fat_sectors + root_entries * 32 // sector

	def fat12(entries):
		table = bytearray(sector)
		for n, value in enumerate(entries):
			offset = n + n // 2
			word = struct.unpack_from("<H", table, offset)[0]
			word = (word & 0x000f) | (value << 4) if n & 1 \
				else (word & 0xf000) | value
			struct.pack_into("<H", table, offset, word)
		return bytes(table)

	# clusters 2 and 3: the EFI and BOOT directories; 4 on: the loader
	clusters = (len(loader) + sector - 1) // sector
	chain = [0xff8, 0xfff, 0xfff, 0xfff]
	if clusters:
		chain += [5 + i for i in range(clusters - 1)] + [0xfff]

	def entry(short, attributes, cluster, size=0):
		raw = bytearray(32)
		raw[0:11] = short
		raw[11] = attributes
		struct.pack_into("<HI", raw, 26, cluster, size)
		return bytes(raw)

	long_name = bytearray(32)
	long_name[0], long_name[11] = 0x41, 0x0f
	root = entry(b"HAIKU ESP  ", 0x08, 0) + entry(b"EFI        ", 0x10, 2)
	efi = entry(b".          ", 0x10, 2) + entry(b"BOOT       ", 0x10, 3)
	boot_dir = bytes(long_name) + entry(name, 0x20, 4 if loader else 0,
		len(loader))
	fs = bytearray(total * sector)
	fs[0:sector] = boot
	fs[sector:2 * sector] = fat12(chain)
	fs[2 * sector:3 * sector] = fat12(chain)
	fs[3 * sector:3 * sector + len(root)] = root
	for cluster, content in ((2, efi), (3, boot_dir), (4, loader)):
		start = (data + cluster - 2) * sector
		fs[start:start + len(content)] = content
	mbr = bytearray(sector)
	struct.pack_into("<BBBBBBBBII", mbr, 446, 0x80, 0, 0, 0, partition_type,
		0, 0, 0, 8, total)
	mbr[510:512] = b"\x55\xaa"
	return bytes(mbr) + bytes(7 * sector) + bytes(fs)

def esp_check(disk):
	directory = tempfile.mkdtemp()
	path = os.path.join(directory, "esp-test.iso")
	with open(path, "wb") as image:
		image.write(disk)
	try:
		return ce_test.check_esp_loader(path)
	finally:
		shutil.rmtree(directory)

pe = b"MZ" + bytes(range(256)) * 6
for label, disk, want in (
		("a non-empty PE loader passes", esp_disk(pe), True),
		("a 0-byte loader fails (known bad)", esp_disk(b""), False),
		("a loader that is not a PE image fails", esp_disk(b"\0" * 900),
			False),
		("no EFI system partition fails", esp_disk(pe, 0x83), False),
		("an ESP without BOOTX64.EFI fails",
			esp_disk(pe, name=b"BOOTIA32EFI"), False)):
	check = esp_check(disk)
	expect("esp_loader: " + label, check["pass"] == want
		and check["name"] == "harness.esp_loader", check["detail"])
check = esp_check(esp_disk(pe))
expect("esp_loader: the detail gives the loader's size",
	"%d bytes" % len(pe) in check["detail"], check["detail"])

# Corrupt images fail harness.esp_loader with a reason instead of crashing
# the harness (PR #46 review). Known bad, on the first version: a huge GPT
# table LBA raised ValueError from seek(), an entry size of 0xffffffff and
# a FAT32 FAT size of 0xffffffff raised MemoryError, and a looping FAT32
# directory chain was read as long as the volume.
def corrupt_disk(kind):
	sector = 512
	mbr = bytearray(sector)
	mbr[510:512] = b"\x55\xaa"
	if kind in ("gpt_lba", "gpt_entry_size"):
		struct.pack_into("<BBBBBBBBII", mbr, 446, 0, 0, 2, 0, 0xee,
			0xff, 0xff, 0xff, 1, 0xffffffff)
		header = bytearray(sector)
		header[0:8] = b"EFI PART"
		table, size = (1 << 62, 128) if kind == "gpt_lba" \
			else (2, 0xffffffff)
		struct.pack_into("<QII", header, 72, table, 128, size)
		return bytes(mbr) + bytes(header) + bytes(32 * sector)
	struct.pack_into("<BBBBBBBBII", mbr, 446, 0x80, 0, 0, 0, 0xef,
		0, 0, 0, 8, 0xffffffff)
	boot = bytearray(sector)
	boot[0:3] = b"\xeb\x58\x90"
	reserved, fat_sectors = 2, 1
	if kind == "fat32_fat_size":
		fat_sectors = 0xffffffff
	# FAT32: no root directory region, more than 65525 clusters
	struct.pack_into("<HBHBHHBH", boot, 11, sector, 1, reserved, 1, 0, 0,
		0xf8, 0)
	struct.pack_into("<II", boot, 32, 200000, fat_sectors)
	struct.pack_into("<I", boot, 44, 2)
	boot[510:512] = b"\x55\xaa"
	fat = bytearray(sector)
	# clusters 0 and 1 reserved; the root directory's cluster 2 points to
	# itself
	struct.pack_into("<III", fat, 0, 0x0ffffff8, 0x0fffffff, 2)
	fs = bytes(boot) + bytes(sector) + bytes(fat) + bytes(4 * sector)
	return bytes(mbr) + bytes(7 * sector) + fs

for kind, label in (
		("gpt_lba", "a GPT table LBA of 2^62"),
		("gpt_entry_size", "a GPT entry size of 0xffffffff"),
		("fat32_fat_size", "a FAT32 FAT size of 0xffffffff"),
		("fat32_loop", "a looping FAT32 directory chain")):
	try:
		check = esp_check(corrupt_disk(kind))
		outcome = (check["pass"] is False
			and check["name"] == "harness.esp_loader"
			and bool(check["detail"]), check["detail"])
	except BaseException as error:
		outcome = (False, "raised %s: %s" % (type(error).__name__, error))
	expect("esp_loader: %s fails cleanly" % label, outcome[0], outcome[1])

# The stall rule's phases (StallWatch): serial silence before the boot
# loader's welcome line is firmware time (--firmware-stall, 600 s with UEFI,
# 180 s with BIOS), from the welcome line on it is the boot (--stall). The
# stream below is the one of 20261128-132738: OVMF silent from 1.1 s to
# 93.2 s, which --stall (90 s) used to take for a hang.
def stall_run(events, stall=90, firmware="uefi", firmware_stall=None,
		end=None, on_nudge=None, firmware_nudge=None):
	"""Feeds a synthetic timed serial stream, [(seconds, bytes)], to the
	stall rule and checks it once a second like boot()'s loop: returns
	(phase, seconds) of the first stall, or None. A nudge (the harness's
	Shift) is not a stall: \a on_nudge(seconds) gives the output the
	guest prints in answer, if any. stall_run.watch is the StallWatch."""
	args = argparse.Namespace(firmware=firmware,
		firmware_stall=firmware_stall, stall=stall)
	limit = ce_test.firmware_stall_limit(args)
	watch = ce_test.StallWatch(0.0)
	stall_run.watch = watch
	events = sorted(events)
	end = events[-1][0] + 1 if end is None else end
	index = 0
	now = 0.0
	while now <= end:
		while index < len(events) and events[index][0] <= now:
			watch.output(*events[index])
			index += 1
		stalled = watch.check(now, stall, limit, firmware_nudge
			if firmware_nudge is not None else ce_test.FIRMWARE_NUDGE)
		if stalled is not None and stalled[0] == "nudge":
			if on_nudge is not None:
				events = events[:index] + sorted(events[index:]
					+ on_nudge(now))
		elif stalled is not None:
			return stalled[0], now
		now += 1.0
	return None

FIRMWARE_LINES = [(1.1, b"BdsDxe: loading Boot0002 \"UEFI QEMU HARDDISK "
	b"QM00001 \" from PciRoot(0x0)/Pci(0x1,0x1)/Ata(Primary,Master,0x0)\r\n")]
def booted(at, until, every=5.0):
	"""The boot loader's welcome line at \a at, then regular output."""
	lines = [(at, b"BdsDxe: starting Boot0002 ...\r\n"),
		(at + 0.3, b"Welcome to the Renga "),		# split between chunks
		(at + 0.31, b"boot loader!\r\nHaiku revision: hrev60381\r\n")]
	t = at + every
	while t < until:
		lines.append((t, b"CE-HARNESS output\r\n"))
		t += every
	return lines

def stall_case(name, want, *a, **k):
	try:
		got = stall_run(*a, **k)
		ok = (got is None) if want is None else (got is not None
			and got[0] == want[0] and abs(got[1] - want[1]) <= 1.0)
	except BaseException as error:
		got, ok = "raised %s: %s" % (type(error).__name__, error), False
	expect("stall: " + name, ok, "got %s, want %s" % (got, want))

stall_case("120 s of firmware silence, then the boot loader: no stall",
	None, FIRMWARE_LINES + booted(121.1, 400))
stall_case("120 s of firmware silence with BIOS (180 s): no stall",
	None, FIRMWARE_LINES + booted(121.1, 400), firmware="bios")
stall_case("silence after the welcome line beyond --stall: boot phase",
	("boot", 121.4 + 90 + 1), FIRMWARE_LINES + booted(121.1, 121.5),
	end=500)
stall_case("firmware silence beyond 600 s (UEFI): firmware phase",
	("firmware", 1.1 + 600 + 1), FIRMWARE_LINES, end=900)
stall_case("firmware silence beyond 180 s (BIOS): firmware phase",
	("firmware", 181), [], firmware="bios", end=400)
stall_case("--firmware-stall 100: firmware phase at 100 s",
	("firmware", 1.1 + 100 + 1), FIRMWARE_LINES + booted(121.1, 400),
	firmware_stall=100)
stall_case("a reboot (OVMF's boot line again) is firmware time again",
	None, FIRMWARE_LINES + booted(121.1, 200) + [(201.0, FIRMWARE_LINES[0][1])]
		+ booted(400.0, 600))

# The nudge: OVMF on this host spins until an input event arrives (every
# such boot resumed 1-3 s after the harness's key; believed to be the
# host's nested KVM). After --firmware-nudge seconds (default 20) of
# firmware-phase silence one Shift, once per silence; never in the boot
# phase, and --stall does not move it.
def nudge_case(name, want, want_nudges, *a, **k):
	try:
		got = stall_run(*a, **k)
		nudges = stall_run.watch.nudges
		ok = ((got is None) if want is None else (got is not None
			and got[0] == want[0] and abs(got[1] - want[1]) <= 1.0)) \
			and [(round(n["at_seconds"]), n["output_after_seconds"])
				for n in nudges] == want_nudges
	except BaseException as error:
		got, nudges, ok = "raised %s: %s" % (type(error).__name__, error), \
			None, False
	expect("stall nudge: " + name, ok, "got %s, nudges %s, want %s, %s"
		% (got, nudges, want, want_nudges))

answers = lambda now: booted(now + 2.0, now + 300)
nudge_case("a waiting firmware answers the nudge: one Shift after 20 s, "
	"no stall", None, [(22, 2.0)], FIRMWARE_LINES, end=300, on_nudge=answers)
nudge_case("--firmware-nudge 45: the nudge comes at 45 s", None, [(47, 2.0)],
	FIRMWARE_LINES, firmware_nudge=45, end=300, on_nudge=answers)
nudge_case("--stall 45 does not move the nudge", None, [(22, 2.0)],
	FIRMWARE_LINES, stall=45, end=300, on_nudge=answers)
nudge_case("no answer: one Shift only, then the firmware stall at 600 s",
	("firmware", 602), [(22, None)], FIRMWARE_LINES, end=900)
nudge_case("BIOS without an answer: one Shift, firmware stall at 180 s",
	("firmware", 181), [(21, None)], [], firmware="bios", end=400)
nudge_case("output resumes without an answer to it: still one nudge",
	None, [(22, 98.1)], FIRMWARE_LINES + booted(120.1, 300))
nudge_case("each silence of the firmware phase gets its own nudge (reboot)",
	None, [(22, 2.0), (271, 2.0)], FIRMWARE_LINES
		+ [(250.0, FIRMWARE_LINES[0][1])], end=600,
	on_nudge=lambda now: booted(now + 2.0, now + 150) if now < 200
		else booted(now + 2.0, 600))
nudge_case("no nudge in the boot phase: Alt+SysRq+D at --stall as before",
	("boot", 211.0), [], FIRMWARE_LINES + booted(10.0, 121.5), end=500)

try:
	stallChecks = ce_test.firmware_stall_checks({
		"boot": {"stall_phase": "firmware", "stall_after_seconds": 1.1},
		"boots": {"wizard": {"stall_phase": "boot"}}})
	quiet = ce_test.firmware_stall_checks({"boot": {"stall_phase": "boot",
		"stall_after_seconds": 200.0}})
	outcome = ([c["name"] for c in stallChecks] == ["harness.firmware_stall"]
		and not stallChecks[0]["pass"] and quiet == [], stallChecks)
except BaseException as error:
	outcome = (False, "raised %s: %s" % (type(error).__name__, error))
expect("stall: a firmware-phase stall fails harness.firmware_stall, a boot "
	"stall does not", outcome[0], str(outcome[1]))

# run.json records the tree a run was built from (infra/harness-hygiene):
# the commit, the branch ("detached" without one) and whether tracked files
# had changes, so that history checks need not guess from timestamps.
def tree_case(name, prepare, want):
	repo = tempfile.mkdtemp()
	try:
		git = lambda *a: subprocess.check_output(("git", "-C", repo) + a,
			text=True, stderr=subprocess.STDOUT).strip()
		git("init", "-q", "-b", "work")
		git("config", "user.email", "selftest@example.invalid")
		git("config", "user.name", "selftest")
		with open(os.path.join(repo, "file"), "w") as handle:
			handle.write("one\n")
		git("add", "file")
		git("commit", "-q", "-m", "one")
		prepare(repo, git)
		state = ce_test.git_tree_state(repo)
		head = git("rev-parse", "HEAD")
		outcome = (state.get("commit") == head
			and all(state.get(key) == value for key, value in want.items()),
			state)
	except BaseException as error:
		outcome = (False, "raised %s: %s" % (type(error).__name__, error))
	finally:
		shutil.rmtree(repo, ignore_errors=True)
	expect("tree: " + name, outcome[0], str(outcome[1]))


def write_file(repo, text):
	with open(os.path.join(repo, "file"), "w") as handle:
		handle.write(text)


tree_case("a clean branch", lambda repo, git: None,
	{"branch": "work", "dirty": False})
tree_case("a changed tracked file is dirty",
	lambda repo, git: write_file(repo, "two\n"),
	{"branch": "work", "dirty": True})
tree_case("an untracked file alone is not (build output, logs)",
	lambda repo, git: open(os.path.join(repo, "new"), "w").close(),
	{"branch": "work", "dirty": False})
tree_case("a detached HEAD", lambda repo, git: git("checkout", "-q",
	"--detach"), {"branch": "detached", "dirty": False})
try:
	outcome = ce_test.git_tree_state(tempfile.gettempdir())
	outcome = (outcome == {"commit": None, "branch": None, "dirty": None},
		outcome)
except BaseException as error:
	outcome = (False, "raised %s: %s" % (type(error).__name__, error))
expect("tree: outside a repository, every field null", outcome[0],
	str(outcome[1]))


# Temporary directories (infra/harness-hygiene): the checks above make
# about a hundred with tempfile.mkdtemp(), holding fake audio.wav,
# serial.log and images; they used to stay in /tmp after every run (some
# 7,400 had filled the 12 GB tmpfs to 96%). A whole selftest run in a child,
# with TMPDIR set to an empty directory of its own, must leave that directory
# empty. The child skips this check (CE_SELFTEST_LEAK_CHILD).
if os.environ.get("CE_SELFTEST_LEAK_CHILD") != "1":
	probe = tempfile.mkdtemp(prefix="ce-selftest-leak.")
	try:
		childEnv = dict(os.environ, TMPDIR=probe, CE_SELFTEST_LEAK_CHILD="1")
		child = subprocess.run([sys.executable, os.path.abspath(__file__)],
			env=childEnv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
			text=True)
		left = sorted(os.listdir(probe))
		expect("temporary directories: a selftest run leaves nothing in its "
			"TMPDIR", child.returncode == 0 and left == [],
			"child exit %d, %d left: %s" % (child.returncode, len(left),
				", ".join(left[:5])))
	finally:
		shutil.rmtree(probe, ignore_errors=True)

print("selftest: %d failure(s)" % failures)
sys.exit(1 if failures else 0)
