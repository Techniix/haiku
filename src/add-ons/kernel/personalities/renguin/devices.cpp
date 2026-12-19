/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	The device allowlist of confined sandboxes (GPU item step 2c;
	docs/design/renguin-security-model.md section 6.2, "Devices").

	Everything runs as uid 0 on Haiku, so nothing refuses the open of a
	device node: a team in a mount namespace other than the first (a later
	table: bubblewrap with --dev-bind /dev, pressure-vessel, Flatpak with
	--device=all) could otherwise open physical memory, raw disks, uinput or
	another session's terminal. renguin_ns_open() asks here before it opens a
	character or block device for such a team. The decision is by the
	node's name in Haiku's devfs, taken from the vnode the walk found
	(devfs_get_device_name()), never from the path the program gave: a bind,
	a link or a Linux name cannot change it. Default: refused.

	- Always allowed: null, zero, full, random, urandom, tty (the
	  controlling terminal), ptmx, and the ptys of the namespace's own devpts
	  instance (a pty reached through a devpts mount).
	- Allowed while the Renguin Manager's switch for the class is on
	  (`sandbox_gamepad`, `sandbox_sound`, `sandbox_dri`, `sandbox_video` in
	  the kernel's "renguin" settings, read at every exec):
	  - gamepad: the gamepad core's input/event<N> (gamepads only: keyboards
	    and mice are input/keyboard and input/mouse, never allowed) and
	    the joystick drivers' joystick/...;
	  - sound: audio/... and midi/...;
	  - dri: render nodes and NVIDIA's nodes (drm.cpp's gpu_node()), never a
	    card's modesetting node under graphics/ (app_server's);
	  - video: video capture, video<N> and video/... (none exist yet:
	    Renguin R11).
	- Everything else is refused (EACCES), among it misc/mem, misc/poke,
	  disk/..., net/..., input/uinput, input/keyboard, input/mouse, and
	  Haiku's terminals pt/... and tt/... reached through a bind of /dev.

	A confined team in the first table (seccomp, no_new_privs, or a
	namespace other than a mount one: security review of step 2c) is
	refused only the never-allowed class; its terminals and the Manager's
	classes stay open (file.cpp's openat, asked before and after the open,
	and renguin_ns_open() for openat2). Unconfined Linux programs keep
	today's /dev.

	The review's other routes: a pty looked up in a devpts instance is
	checked again after the open (renguin_devpts_holds(): its master may
	have closed meanwhile); a program or ELF interpreter must be a regular
	file (mountns.cpp, loader.cpp); a /proc/self/fd reopen of a device the
	team may not open is only a duplicate, so a descriptor passed in keeps
	its access and gains none; an O_PATH descriptor opens nothing.
*/


#include "renguin.h"

#include <string.h>

#include <fs/devfs.h>


static int32 sEnabledClasses = RENGUIN_DEVICE_GAMEPAD | RENGUIN_DEVICE_SOUND
	| RENGUIN_DEVICE_DRI;


//! "name" is \a prefix followed by a decimal number and nothing else
static bool
numbered(const char* name, const char* prefix)
{
	size_t length = strlen(prefix);
	if (strncmp(name, prefix, length) != 0)
		return false;
	const char* digits = name + length;
	if (*digits == '\0')
		return false;
	for (; *digits != '\0'; digits++) {
		if (*digits < '0' || *digits > '9')
			return false;
	}
	return true;
}


//! \a name is \a directory itself or below it ("audio" for "audio/...")
static bool
below(const char* name, const char* directory)
{
	size_t length = strlen(directory);
	return strncmp(name, directory, length) == 0 && name[length] == '/'
		&& name[length + 1] != '\0';
}


uint32
renguin_device_class(const char* name)
{
	static const char* const kAlways[] = { "null", "zero", "full", "random",
		"urandom", "tty", "ptmx" };
	for (size_t i = 0; i < B_COUNT_OF(kAlways); i++) {
		if (strcmp(name, kAlways[i]) == 0)
			return RENGUIN_DEVICE_ALWAYS;
	}
	if (numbered(name, "input/event") || below(name, "joystick"))
		return RENGUIN_DEVICE_GAMEPAD;
	if (below(name, "audio") || below(name, "midi"))
		return RENGUIN_DEVICE_SOUND;
	if (renguin_gpu_device_kind(name) != RENGUIN_GPU_NONE)
		return RENGUIN_DEVICE_DRI;
	if (numbered(name, "video") || below(name, "video"))
		return RENGUIN_DEVICE_VIDEO;
	if (below(name, "pt") || below(name, "tt"))
		return RENGUIN_DEVICE_TERMINAL;
	return RENGUIN_DEVICE_NEVER;
}


void
renguin_device_settings(uint32 enabledClasses)
{
	atomic_set(&sEnabledClasses, (int32)(enabledClasses
		& (RENGUIN_DEVICE_GAMEPAD | RENGUIN_DEVICE_SOUND | RENGUIN_DEVICE_DRI
			| RENGUIN_DEVICE_VIDEO)));
}


bool
renguin_device_open_allowed(const struct stat& st, bool laterTable,
	bool viaDevpts)
{
	if (!S_ISCHR(st.st_mode) && !S_ISBLK(st.st_mode))
		return true;
	if (viaDevpts && laterTable)
		return true;		// a pty of the namespace's own devpts instance
	char name[B_PATH_NAME_LENGTH];
	if (devfs_get_device_name(st.st_dev, st.st_ino, name, sizeof(name))
			!= B_OK) {
		return false;		// a block device, or not in devfs
	}
	uint32 deviceClass = renguin_device_class(name);
	if (deviceClass == RENGUIN_DEVICE_NEVER)
		return false;
	if (!laterTable || deviceClass == RENGUIN_DEVICE_ALWAYS)
		return true;
	if (deviceClass == RENGUIN_DEVICE_TERMINAL)
		return false;		// other sessions' terminals, through /dev
	return (atomic_get(&sEnabledClasses) & deviceClass) != 0;
}
