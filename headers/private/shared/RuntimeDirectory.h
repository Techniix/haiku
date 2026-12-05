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


/*!	Whether the directory open in \a fd is usable as the runtime
	directory: a directory, the calling user's, writable by nobody else
	(review of PR #121: one that others could write to may hold anything
	they put there, so it is refused, not just made 0700). One that is only
	readable or searchable by others is made 0700. Why it is refused goes
	into \a reason (may be NULL).
*/
static inline status_t
check_runtime_directory_fd(int fd, char* reason, size_t reasonSize)
{
	struct stat st;
	if (fstat(fd, &st) != 0) {
		if (reason != NULL)
			snprintf(reason, reasonSize, "fstat: %s", strerror(errno));
		return B_NOT_ALLOWED;
	}
	if (!S_ISDIR(st.st_mode)) {
		if (reason != NULL)
			snprintf(reason, reasonSize, "not a directory");
		return B_NOT_ALLOWED;
	}
	if (st.st_uid != getuid()) {
		if (reason != NULL) {
			snprintf(reason, reasonSize, "owned by uid %d, not %d",
				(int)st.st_uid, (int)getuid());
		}
		return B_NOT_ALLOWED;
	}
	if ((st.st_mode & 022) != 0) {
		if (reason != NULL) {
			snprintf(reason, reasonSize, "writable by others (mode %o)",
				(unsigned)(st.st_mode & 07777));
		}
		return B_NOT_ALLOWED;
	}
	if ((st.st_mode & 077) != 0 && fchmod(fd, 0700) != 0) {
		if (reason != NULL)
			snprintf(reason, reasonSize, "chmod 0700: %s", strerror(errno));
		return B_NOT_ALLOWED;
	}
	return B_OK;
}


/*!	Whether \a path is a usable runtime directory (opened without following
	a link: a link is refused); see check_runtime_directory_fd()
*/
static inline status_t
check_runtime_directory(const char* path, char* reason = NULL,
	size_t reasonSize = 0)
{
	int fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) {
		int error = errno;
		if (reason != NULL) {
			snprintf(reason, reasonSize, "%s",
				error == ENOENT ? "missing" : "a link, or not a directory");
		}
		return error == ENOENT ? B_ENTRY_NOT_FOUND : B_NOT_ALLOWED;
	}
	status_t status = check_runtime_directory_fd(fd, reason, reasonSize);
	close(fd);
	return status;
}


/*!	Opens (and makes, mode \a mode, if missing) the directory \a name in
	\a parent, without following a link; checks a parent of the runtime
	directory: the system's or the user's, writable by nobody else.
	Review of PR #121 (C): every step by descriptor, so no name on the way
	can be swapped for a link between the check and the use.
*/
static inline int
open_runtime_parent(int parent, const char* name, mode_t mode,
	char* reason, size_t reasonSize)
{
	if (mkdirat(parent, name, mode) != 0 && errno != EEXIST) {
		if (reason != NULL)
			snprintf(reason, reasonSize, "mkdir %s: %s", name, strerror(errno));
		return -1;
	}
	int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW
		| O_CLOEXEC);
	if (fd < 0) {
		if (reason != NULL)
			snprintf(reason, reasonSize, "%s: a link, or not a directory", name);
		return -1;
	}
	struct stat st;
	if (fstat(fd, &st) != 0 || (st.st_uid != 0 && st.st_uid != getuid())
		|| (st.st_mode & 022) != 0) {
		if (reason != NULL) {
			snprintf(reason, reasonSize, "%s: not the system's or the user's, "
				"or writable by others", name);
		}
		close(fd);
		return -1;
	}
	return fd;
}


/*!	Makes the calling user's runtime directory if it is missing (and
	/boot/system/var/run and .../user above it, 0755), each step by
	descriptor without following a link, checks it
	(check_runtime_directory_fd()) and puts its path in \a path. Why it is
	refused goes into \a reason (review of PR #121 (D): the servers log it).
*/
static inline status_t
make_runtime_directory(char* path, size_t size, char* reason = NULL,
	size_t reasonSize = 0)
{
	get_runtime_directory(path, size);
	int var = open("/boot/system/var", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (var < 0) {
		if (reason != NULL)
			snprintf(reason, reasonSize, "/boot/system/var: %s", strerror(errno));
		return B_NOT_ALLOWED;
	}
	int run = open_runtime_parent(var, "run", 0755, reason, reasonSize);
	close(var);
	if (run < 0)
		return B_NOT_ALLOWED;
	int user = open_runtime_parent(run, "user", 0755, reason, reasonSize);
	close(run);
	if (user < 0)
		return B_NOT_ALLOWED;
	char name[16];
	snprintf(name, sizeof(name), "%d", (int)getuid());
	if (mkdirat(user, name, 0700) != 0 && errno != EEXIST) {
		if (reason != NULL)
			snprintf(reason, reasonSize, "mkdir: %s", strerror(errno));
		close(user);
		return B_NOT_ALLOWED;
	}
	int fd = openat(user, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW
		| O_CLOEXEC);
	close(user);
	if (fd < 0) {
		if (reason != NULL)
			snprintf(reason, reasonSize, "a link, or not a directory");
		return B_NOT_ALLOWED;
	}
	status_t status = check_runtime_directory_fd(fd, reason, reasonSize);
	close(fd);
	return status;
}


}	// namespace BPrivate


using BPrivate::get_runtime_directory;
using BPrivate::check_runtime_directory;
using BPrivate::make_runtime_directory;


#endif	// _RUNTIME_DIRECTORY_H
