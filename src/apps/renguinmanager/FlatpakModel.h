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

/*!	The permissions in \a permissions (flatpak info --show-permissions)
	that reach a native Renga server, which acts with the user's rights for
	any client and has not yet had its review (security model, "Native
	helpers"): the Manager marks them "not confined". Each is a code:
	"wayland", "x11", "pulseaudio", "session-bus", "system-bus",
	"session-bus-names" (talk rights through xdg-dbus-proxy),
	"system-bus-names", "devices" (devices=all: not yet checked against an
	allowlist).
*/
void		NotConfined(const BString& permissions,
				std::vector<BString>& codes);

// flatpak --user <arguments>; its exit status (0: success; -1: it could
// not be run), its standard output and error in *output
int			Run(const std::vector<BString>& arguments, BString* output);

status_t	List(std::vector<App>& apps, BString* error = NULL);
status_t	Search(const char* text, std::vector<App>& apps,
				BString* error = NULL);
status_t	Permissions(const char* id, BString& text);
status_t	Install(const char* remote, const char* id, BString& output);
status_t	Remove(const char* id, BString& output);

// The Flathub remote: from \a source, a .flatpakrepo file or URL (NULL:
// Flathub's own, https://dl.flathub.org/repo/flathub.flatpakrepo, which
// needs the network); nothing if it is there already
status_t	AddFlathub(const char* source, BString& output);
extern const char* const kFlathubRepo;


}	// namespace RenguinFlatpak


#endif	// FLATPAK_MODEL_H
