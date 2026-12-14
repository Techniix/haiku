#!/usr/bin/env python3
"""Brings debian.pins up to date (roadmap F-27, Steam groundwork).

    update-debian-pins.py [<pins file>]

debian.pins names the Debian packages of the harness's Debian root
(build-debian-root.sh), pinned by pool path and SHA-256. Its header says
what they come from:

    suite <name>             the Debian suite (trixie)
    arch <name>              the architecture of every layer (amd64 if
                             not given)
    arch <layer> <name>      one layer's architecture (batch 18, R14: the
                             base-i386 and dev-i386 layers of the
                             multiarch root are i386)
    snapshot <timestamp>     the snapshot.debian.org time the pins are from;
                             build-debian-root.sh fetches a pinned file from
                             there when deb.debian.org no longer has it
    seeds <layer> <pkg...>   packages a layer needs; their Depends and
                             Pre-Depends are added (first alternative)
    nodeps <layer> <pkg...>  packages taken without their dependencies
                             (the dev layer: headers and link files only)
    exclude <layer> <pkg...> dependencies a layer leaves out

Layers, in order: base (always in harness images), base-i386 (its i386
side, always beside it), gl (Mesa, renga-* harness images only), debug
(gdb and strace, renga-* harness images only), wine and wine-i386 (batch
18, R16 PR 4: Wine, an optional layer of renga-* harness images built
with ce-test.py --wine), dev and dev-i386 (only used
to build the test programs, never installed). A package already in an
earlier layer of the same architecture is not repeated.

Multiarch (R14), as dpkg sees it: a dependency of an i386 package on an
"Architecture: all" or "Multi-Arch: foreign" package is met by an earlier
layer's package of either architecture (an "all" package is the same file
for both); "Multi-Arch: same" packages taken for both architectures must
have the same version (their shared files must be identical; the root's
build checks that file by file), or the script stops.

The script downloads the suite's Packages index for each architecture
(about 10 MB each), resolves the layers and rewrites the pin lines,
keeping the header. It then sets "snapshot" to the current time (UTC), so
the files stay fetchable from snapshot.debian.org after a point release
replaces them. One file and one run for both architectures, so that both
are resolved against the same moment of the archive.

Limits: only the suite's main archive is resolved (point releases), not
trixie-security; and the pins are trust on first use: the index comes over
HTTPS from the mirror, its Release signature is not checked, and the
SHA-256 sums it gives are what build-debian-root.sh checks from then on.
"""

import datetime
import lzma
import os
import re
import sys
import tempfile
import urllib.request

LAYERS = ("base", "base-i386", "gl", "debug", "wine", "wine-i386", "dev",
	"dev-i386")
MIRROR = os.environ.get("RENGUIN_DEBIAN_MIRROR", "https://deb.debian.org/debian")


def _order(character):
	if character == "~":
		return -1
	if character.isalpha():
		return ord(character)
	return ord(character) + 256


def _compare_part(a, b):
	"""dpkg's comparison of an upstream version or revision."""
	while a or b:
		textA = re.match(r"[^0-9]*", a).group()
		textB = re.match(r"[^0-9]*", b).group()
		a, b = a[len(textA):], b[len(textB):]
		for i in range(max(len(textA), len(textB))):
			x = _order(textA[i]) if i < len(textA) else 0
			y = _order(textB[i]) if i < len(textB) else 0
			if x != y:
				return -1 if x < y else 1
		numberA = re.match(r"[0-9]*", a).group()
		numberB = re.match(r"[0-9]*", b).group()
		a, b = a[len(numberA):], b[len(numberB):]
		x, y = int(numberA or 0), int(numberB or 0)
		if x != y:
			return -1 if x < y else 1
	return 0


def compare_versions(a, b):
	"""-1, 0 or 1 as Debian orders versions [epoch:]upstream[-revision]."""
	def split(version):
		epoch, _, rest = version.rpartition(":") if ":" in version \
			else ("0", "", version)
		upstream, _, revision = rest.rpartition("-") if "-" in rest \
			else (rest, "", "0")
		return int(epoch or 0), upstream, revision
	epochA, upstreamA, revisionA = split(a)
	epochB, upstreamB, revisionB = split(b)
	if epochA != epochB:
		return -1 if epochA < epochB else 1
	return _compare_part(upstreamA, upstreamB) \
		or _compare_part(revisionA, revisionB)


def parse_index(text):
	packages = {}
	provides = {}
	for block in text.split("\n\n"):
		fields = {}
		key = None
		for line in block.split("\n"):
			if line.startswith(" ") and key is not None:
				continue
			if ":" in line:
				key, value = line.split(":", 1)
				fields[key] = value.strip()
		name = fields.get("Package")
		if name is None:
			continue
		# several versions of one package in the index (linux-libc-dev in
		# trixie): keep the newest, by Debian's version ordering
		if name in packages and compare_versions(fields.get("Version", "0"),
				packages[name].get("Version", "0")) <= 0:
			continue
		packages[name] = fields
		for entry in fields.get("Provides", "").split(","):
			entry = entry.strip().split(" ")[0]
			if entry:
				provides.setdefault(entry, name)
	return packages, provides


def dependencies(fields):
	for field in ("Pre-Depends", "Depends"):
		for group in fields.get(field, "").split(","):
			group = group.strip()
			if not group:
				continue
			yield [re.sub(r"[ (].*", "", choice.strip()).split(":")[0]
				for choice in group.split("|")]


def shared(fields):
	"""An "all" or "Multi-Arch: foreign" package: one of either
	architecture meets a dependency on it."""
	return fields.get("Architecture") == "all" \
		or fields.get("Multi-Arch") == "foreign"


def resolve(packages, provides, seeds, excluded, taken, foreign=()):
	"""taken: names of earlier layers of this architecture; foreign: the
	other architecture's earlier "all" and "Multi-Arch: foreign" ones."""
	result = {}
	todo = list(seeds)
	taken = set(taken) | {name for name in foreign
		if name in packages and shared(packages[name])}
	while todo:
		name = todo.pop()
		if name in result or name in taken or name in excluded:
			continue
		if name not in packages:
			if name in provides:
				todo.append(provides[name])
				continue
			sys.exit("update-debian-pins.py: no package %s" % name)
		result[name] = packages[name]
		for choices in dependencies(packages[name]):
			if any(c in result or c in taken for c in choices):
				continue
			todo.append(choices[0])
	return result


def main():
	pins = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
		os.path.dirname(os.path.abspath(__file__)), "debian.pins")
	header = []
	suite = None
	arch = "amd64"
	layerArch = {}
	seeds = {layer: [] for layer in LAYERS}
	nodeps = {layer: [] for layer in LAYERS}
	excluded = {layer: set() for layer in LAYERS}
	with open(pins) as file:
		for line in file:
			words = line.split()
			if words and words[0] in LAYERS:
				continue
			header.append(line)
			if not words or words[0].startswith("#"):
				continue
			if words[0] == "suite":
				suite = words[1]
			elif words[0] == "arch" and len(words) == 3:
				if words[1] not in LAYERS:
					sys.exit("update-debian-pins.py: no layer %s" % words[1])
				layerArch[words[1]] = words[2]
			elif words[0] == "arch":
				arch = words[1]
			elif words[0] in ("seeds", "nodeps", "exclude"):
				target = {"seeds": seeds, "nodeps": nodeps,
					"exclude": excluded}[words[0]]
				if words[0] == "exclude":
					target[words[1]].update(words[2:])
				else:
					target[words[1]].extend(words[2:])
	if suite is None:
		sys.exit("update-debian-pins.py: no suite in %s" % pins)

	archOf = {layer: layerArch.get(layer, arch) for layer in LAYERS}
	used = [layer for layer in LAYERS if seeds[layer] or nodeps[layer]]
	indexes = {}
	with tempfile.TemporaryDirectory() as work:
		for name in sorted({archOf[layer] for layer in used}):
			url = "%s/dists/%s/main/binary-%s/Packages.xz" % (MIRROR, suite,
				name)
			index = os.path.join(work, "Packages-%s.xz" % name)
			urllib.request.urlretrieve(url, index)
			with lzma.open(index, "rt") as file:
				indexes[name] = parse_index(file.read())

	taken = {name: {} for name in indexes}
	lines = []
	for layer in used:
		here = archOf[layer]
		packages, provides = indexes[here]
		foreign = set()
		for other, chosenThere in taken.items():
			if other != here:
				foreign.update(name for name, fields in chosenThere.items()
					if shared(fields))
		chosen = resolve(packages, provides, seeds[layer], excluded[layer],
			taken[here], foreign)
		for name in nodeps[layer]:
			if name not in packages:
				sys.exit("update-debian-pins.py: no package %s" % name)
			chosen[name] = packages[name]
		for name in sorted(chosen):
			fields = chosen[name]
			lines.append("%s %s %s\n" % (layer, fields["Filename"],
				fields["SHA256"]))
		taken[here].update(chosen)

	# Multi-Arch: same packages of both architectures: one version
	mismatched = []
	for name, fields in taken.get("i386", {}).items():
		other = taken.get("amd64", {}).get(name)
		if other is not None and fields.get("Multi-Arch") == "same" \
				and other.get("Version") != fields.get("Version"):
			mismatched.append("%s %s (amd64) and %s (i386)" % (name,
				other.get("Version"), fields.get("Version")))
	if mismatched:
		sys.exit("update-debian-pins.py: Multi-Arch: same packages with "
			"differing versions: " + "; ".join(mismatched))

	now = datetime.datetime.now(datetime.timezone.utc)
	stamp = now.strftime("%Y%m%dT%H%M%SZ")
	header = [("snapshot %s\n" % stamp) if line.startswith("snapshot ")
		else line for line in header]
	with open(pins + ".tmp", "w") as file:
		file.writelines(header)
		file.writelines(lines)
	os.replace(pins + ".tmp", pins)
	print("%s: %d packages, snapshot %s" % (pins, len(lines), stamp))


if __name__ == "__main__":
	main()
