/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


/*!	Process descriptors (Renga, roadmap F-69): the user API of the kernel's
	pidfd object (src/system/kernel/events/pidfd.cpp). waitid(P_PIDFD) is in
	posix/sys/wait.cpp.
*/


#include <sys/pidfd.h>

#include <errno.h>

#include <errno_private.h>
#include <syscall_utils.h>
#include <syscalls.h>


int
pidfd_open(pid_t pid, unsigned int flags)
{
	int fd = _kern_pidfd_open(pid, flags);
	if (fd < 0) {
		__set_errno(fd);
		return -1;
	}
	return fd;
}


int
pidfd_send_signal(int pidfd, int sig, siginfo_t* info, unsigned int flags)
{
	RETURN_AND_SET_ERRNO(_kern_pidfd_send_signal(pidfd, sig, info, flags));
}


int
pidfd_getfd(int pidfd, int targetfd, unsigned int flags)
{
	int fd = _kern_pidfd_getfd(pidfd, targetfd, flags);
	if (fd < 0) {
		__set_errno(fd);
		return -1;
	}
	return fd;
}


pid_t
pidfd_getpid(int pidfd)
{
	pid_t pid = _kern_pidfd_get_pid(pidfd);
	if (pid < 0) {
		__set_errno(pid);
		return -1;
	}
	return pid;
}
