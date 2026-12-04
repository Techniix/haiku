/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * Process descriptors (Renga, roadmap F-69): a file descriptor that refers
 * to one process, as Linux's <sys/pidfd.h> (glibc 2.36+) offers. In libroot.
 * The descriptor is readable with poll(), select() and epoll once the
 * process has exited; waitid(P_PIDFD, fd, ...) waits for it when it is a
 * child. See 3rdparty/ce/PORTING.md, "Process descriptors (pidfd)".
 */
#ifndef _SYS_PIDFD_H
#define _SYS_PIDFD_H


#include <features.h>

#if !defined(_POSIX_C_SOURCE) || defined(_DEFAULT_SOURCE) \
	|| defined(_GNU_SOURCE)

#include <fcntl.h>
#include <signal.h>
#include <sys/cdefs.h>
#include <sys/types.h>


/* flags for pidfd_open() */
#define PIDFD_NONBLOCK	O_NONBLOCK


__BEGIN_DECLS


int		pidfd_open(pid_t pid, unsigned int flags);
int		pidfd_send_signal(int pidfd, int sig, siginfo_t* info,
			unsigned int flags);
int		pidfd_getfd(int pidfd, int targetfd, unsigned int flags);
pid_t	pidfd_getpid(int pidfd);


__END_DECLS

#endif	/* !_POSIX_C_SOURCE || _DEFAULT_SOURCE || _GNU_SOURCE */


#endif	/* _SYS_PIDFD_H */
