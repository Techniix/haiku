/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _RUNTIME_DIRECTORY_H
#define _RUNTIME_DIRECTORY_H


/*!	fix/xdg-runtime-private: the user's runtime directory (XDG_RUNTIME_DIR),
	which holds the session bus (also the system bus) and the Wayland
	compositor's socket: /boot/system/var/run/user/<uid>, a directory of the
	user's own, mode 0700. Not in the shared /tmp any more, where any
	program, and a Flatpak application granted /tmp, could reach it.
	Renga's servers (session_bus, wayland_compositor), the "linux" command
	and the Renguin Manager use these; SetupEnvironment makes the same
	directory for the shell.
*/


#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <SupportDefs.h>


namespace BPrivate {


static const char* const kRuntimeDirectoryBase = "/boot/system/var/run/user";


//! The calling user's runtime directory's path (it may not exist yet)
static inline void
get_runtime_directory(char* path, size_t size)
{
	snprintf(path, size, "%s/%d", kRuntimeDirectoryBase, (int)getuid());
}


/*!	Whether \a path is a usable runtime directory: a directory (not a link),
	the calling user's, nobody else's to enter. One that is the user's
	with a wider mode is made 0700; anything else is refused
	(B_NOT_ALLOWED), never used.
*/
static inline status_t
check_runtime_directory(const char* path)
{
	int fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return errno == ENOENT ? B_ENTRY_NOT_FOUND : B_NOT_ALLOWED;
	struct stat st;
	status_t status = B_OK;
	if (fstat(fd, &st) != 0 || !S_ISDIR(st.st_mode)
		|| st.st_uid != getuid()) {
		status = B_NOT_ALLOWED;
	} else if ((st.st_mode & 077) != 0 && fchmod(fd, 0700) != 0)
		status = B_NOT_ALLOWED;
	close(fd);
	return status;
}


/*!	Makes the calling user's runtime directory if it is missing (and the
	directories above it: 0755, refused if one is a link or not the user's
	or the system's), checks it (check_runtime_directory()) and puts its
	path in \a path.
*/
static inline status_t
make_runtime_directory(char* path, size_t size)
{
	get_runtime_directory(path, size);
	static const char* const kParents[] = { "/boot/system/var/run",
		kRuntimeDirectoryBase };
	for (size_t i = 0; i < sizeof(kParents) / sizeof(kParents[0]); i++) {
		if (mkdir(kParents[i], 0755) != 0 && errno != EEXIST)
			return B_NOT_ALLOWED;
		struct stat st;
		if (lstat(kParents[i], &st) != 0 || !S_ISDIR(st.st_mode)
			|| (st.st_uid != 0 && st.st_uid != getuid())
			|| (st.st_mode & 022) != 0) {
			return B_NOT_ALLOWED;
		}
	}
	if (mkdir(path, 0700) != 0 && errno != EEXIST)
		return B_NOT_ALLOWED;
	return check_runtime_directory(path);
}


}	// namespace BPrivate


using BPrivate::get_runtime_directory;
using BPrivate::check_runtime_directory;
using BPrivate::make_runtime_directory;


#endif	// _RUNTIME_DIRECTORY_H
