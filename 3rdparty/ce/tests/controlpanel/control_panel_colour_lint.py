#!/usr/bin/env python3
# Copyright 2026, Renga contributors.
# Distributed under the terms of the MIT License.
"""Control Panel audit piece 12: the literal-colour lint.

The Control Panel follows the system's colours (light and dark themes), so
its sources take colours from ui_color() and tint_color(), never from
numbers. This lint reads the Control Panel's Jamfile, finds every source
file it compiles (through its SEARCH_SOURCE folders) and the Control Panel's
private headers, and reports each literal colour:

  - make_color(<numbers>)
  - an rgb_color written as { r, g, b } or { r, g, b, a }
  - SetHighColor/SetLowColor/SetViewColor with numbers

A literal colour that is meant (a colour the user chooses from, a level
meter's green, amber and red) carries a comment with "literal colour:" and
the reason on its line or within the three lines above it; a table of them
that runs on line by line from there is covered as a whole.

Usage: control_panel_colour_lint.py [haiku tree]   (exit 1 on findings)
"""

import os
import re
import sys

LITERAL = [
	re.compile(r"make_color\(\s*\d"),
	re.compile(r"\{\s*\d{1,3}\s*,\s*\d{1,3}\s*,\s*\d{1,3}\s*(,\s*\d{1,3}\s*)?\}"),
	re.compile(r"Set(High|Low|View)Color\(\s*\d"),
]
REASON = "literal colour:"
HEADERS = [
	"headers/private/shared/ScreenFit.h",
	"headers/private/shared/control_panel_index.h",
	"headers/private/shared/control_panel_redirect.h",
]


def sources(top):
	"""The files the Control Panel's Jamfile compiles, and where they are."""
	jamfile = os.path.join(top, "src/apps/controlpanel/Jamfile")
	text = open(jamfile).read()
	folders = {}
	for name, parts in re.findall(
			r"local\s+(\w+)\s*=\s*\[\s*FDirName\s+\$\(HAIKU_TOP\)\s+([^\]]+)\]",
			text):
		folders[name] = os.path.join(top, *parts.split())
	search = [os.path.join(top, "src/apps/controlpanel")]
	for match in re.findall(r"SEARCH_SOURCE\s*\+=\s*([^;]+);", text):
		for variable in re.findall(r"\$\((\w+)\)", match):
			if variable in folders:
				search.append(folders[variable])
	application = re.search(r"Application\s+ControlPanel\s*:(.*?):", text,
		re.S)
	files = []
	for name in application.group(1).split():
		for folder in search:
			path = os.path.join(folder, name)
			if os.path.exists(path):
				files.append(path)
				break
		else:
			print("control_panel_colour_lint: %s not found" % name)
			files.append(None)
	return [f for f in files if f is not None], files.count(None)


def findings(path):
	lines = open(path, errors="replace").read().split("\n")
	found = []
	exempt = False
	for number, line in enumerate(lines):
		code = line.split("//")[0]
		if not any(pattern.search(code) for pattern in LITERAL):
			exempt = False
			continue
		# a reason covers its line, the three below it, and a table of
		# literal colours that runs on from there line by line
		context = lines[max(0, number - 3):number + 1]
		if exempt or any(REASON in earlier for earlier in context):
			exempt = True
			continue
		found.append((number + 1, line.strip()))
	return found


def main():
	top = sys.argv[1] if len(sys.argv) > 1 else os.path.normpath(
		os.path.join(os.path.dirname(os.path.abspath(__file__)),
			"../../../.."))
	files, missing = sources(top)
	files += [os.path.join(top, header) for header in HEADERS
		if os.path.exists(os.path.join(top, header))]
	total = 0
	for path in files:
		for number, line in findings(path):
			print("%s:%d: literal colour: %s"
				% (os.path.relpath(path, top), number, line))
			total += 1
	print("control_panel_colour_lint: %d files, %d literal colours without "
		"a reason%s" % (len(files), total,
			", %d sources not found" % missing if missing else ""))
	return 1 if total or missing else 0


if __name__ == "__main__":
	sys.exit(main())
