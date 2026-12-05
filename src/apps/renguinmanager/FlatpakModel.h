/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef FLATPAK_MODEL_H
#define FLATPAK_MODEL_H


#include <String.h>

#include <vector>


/*!	R5 PR B: Flatpak for the Renguin Manager's Flatpak tab and its
	"--flatpak" command line (the tests use the same code). Every call runs
	the Linux root's flatpak, for the user's own installation ("--user"),
	through the "linux" command, as a separate program: the arguments go
	to it as arguments, never through a shell's parsing. Each call waits
	for flatpak to end; the tab runs them in a thread of its own.
*/
namespace RenguinFlatpak {


struct App {
	BString	id;			// org.example.App
	BString	name;		// as the remote or the installation names it
	BString	origin;		// the remote it comes from (or its remotes)
};


// Whether the Linux root has flatpak (the "linux" command and the Flatpak
// layer: "apk add flatpak", or the harness's layer)
bool		Available();
// Whether Flatpak's programs run sandboxed: the switches "flatpak" and
// "flatpak_sandbox" both on (Alpine's bubblewrap; off: Renga's shim)
bool		SandboxEnforced();

/*!	The permissions in \a permissions (flatpak info --show-permissions,
	or remote-info --show-metadata) that the sandbox does not confine on
	Renga: they reach a native Renga server (which acts with the user's
	rights for any client and has not yet had its review: security model,
	"Native helpers"), Renga's settings or programs, or the host's
	loopback. The Manager marks them "not confined". Each is a code, in the
	order the permissions name them:
	"network" (shared=network: the host's loopback), "wayland", "x11",
	"pulseaudio", "session-bus", "system-bus" (on Renga the session bus
	too), "devices" (devices=all), "devices-input", "home", "host",
	"host-os", "host-etc", "home-config" (~/config...), "boot" (/boot...),
	"xdg-run" (xdg-run...: the real buses and Wayland), "tmp" (/tmp... and
	/var/tmp...: the same, in the shared /tmp), "var" (/var, which holds
	/var/tmp), "cache" (xdg-cache, ~/.cache...), "linux-settings"
	(xdg-config, ~/.config..., the shell's dotfiles: settings of unsandboxed
	Linux programs), each of the file system ones with ":ro" when
	read-only; a path is also checked with its links followed in the Linux
	root, "session-bus-names" and "system-bus-names" (names
	reached through xdg-dbus-proxy), "flatpak-spawn"
	(org.freedesktop.Flatpak: programs started on the host).
*/
void		NotConfined(const BString& permissions,
				std::vector<BString>& codes, const char* appID = NULL);
	// review of PR #116, round 3: a file system grant is confined only
	// inside the safe folders (xdg-download, -documents, -music, -pictures,
	// -videos, -desktop, -templates, -public-share) or ~/.var/app/<appID>,
	// its links followed; others are marked "<reason>\t<grant>\t<where it
	// leads>\t<rw|ro>" (reasons: home, host, host-os, host-etc, host-root,
	// home-config, linux-settings, cache, data, xdg-run, tmp, var, run,
	// boot, system, linux-system, other; "may-change" for a confined one
	// nested under another writable grant or not there yet)

// flatpak --user <arguments>; its exit status (0: success; -1: it could
// not be run), its standard output and error in *output
int			Run(const std::vector<BString>& arguments, BString* output);

status_t	List(std::vector<App>& apps, BString* error = NULL);
status_t	Search(const char* text, std::vector<App>& apps,
				BString* error = NULL);
status_t	Permissions(const char* id, BString& text);
status_t	Preview(const char* remote, const char* id, BString& metadata);
	// the permissions an application asks for, from \a remote, before
	// it is installed (flatpak remote-info --show-metadata)
status_t	Install(const char* remote, const char* id, BString& output);
status_t	Remove(const char* id, BString& output);

// The Flathub remote: from \a source, a .flatpakrepo file or URL (NULL:
// Flathub's URL with the key of the Manager's pinned copy, FlathubRepo.h,
// on standard input; no network and no file needed). There already: its
// key is imported again when it is missing. B_OK only with Flathub's key
// alone, not expired (FlathubKeyState())
status_t	AddFlathub(const char* source, BString& output);

enum FlathubKey {
	kFlathubKeyOK,
	kFlathubKeyMissing,		// no key (or no flathub remote)
	kFlathubKeyOther,		// other keys than Flathub's, or more
	kFlathubKeyExpired		// Flathub's, past 2027-06-14
};
// The flathub remote's signing keys (ostree remote gpg-list-keys, in
// *listing), checked by Flathub's fingerprint
FlathubKey	FlathubKeyState(BString* listing = NULL);
extern const char* const kFlathubRepo;


}	// namespace RenguinFlatpak


#endif	// FLATPAK_MODEL_H
