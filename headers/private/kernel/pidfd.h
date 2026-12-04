/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _KERNEL_PIDFD_H
#define _KERNEL_PIDFD_H


#include <OS.h>
#include <signal.h>


#ifdef __cplusplus
namespace BKernel {
	struct Team;
}

extern "C" {
#endif


/* System calls (Renga, roadmap F-69 and R4; user API in libroot,
   <sys/pidfd.h>) */
extern int		_user_pidfd_open(pid_t pid, uint32 flags);
extern status_t	_user_pidfd_send_signal(int fd, int signal,
					const siginfo_t* userInfo, uint32 flags);
extern int		_user_pidfd_getfd(int pidfd, int targetFD, uint32 flags);
extern pid_t	_user_pidfd_get_pid(int fd);

struct file_descriptor;

/* Kernel API, for a personality that offers process descriptors to its
   programs (Renguin's pidfd_open(), CLONE_PIDFD, waitid(P_PIDFD)). The
   descriptor is the same object the native calls make. */
extern int		pidfd_create(team_id team, int openFlags, bool kernel,
					bool exitedOK);
	/* a new descriptor for \a team in the current team's table (or the
	   kernel's), with O_CLOEXEC, O_CLOFORK and O_NONBLOCK from
	   \a openFlags; B_BAD_TEAM_ID if \a team does not exist, unless
	   \a exitedOK (the caller knows it existed: an exited descriptor) */
extern int		pidfd_open_team(team_id team, int openFlags);
	/* pidfd_open(): a live team, or a zombie child of the caller (exited
	   descriptor); B_BAD_VALUE for a thread, B_BAD_TEAM_ID for nothing */
extern status_t	pidfd_get_team(int fd, bool kernel, team_id* _team,
					bool* _exited, int* _openMode);
	/* the team \a fd (of the current team, or the kernel's) refers to:
	   B_FILE_ERROR if \a fd is not open, B_BAD_VALUE if it is not a
	   process descriptor */
extern bool		pidfd_is_descriptor(struct file_descriptor* descriptor);
extern int		pidfd_copy_team_fd(team_id team, int targetFD, int openFlags,
					bool (*allowed)(struct BKernel::Team* team, void* cookie),
					void* cookie);
	/* pidfd_getfd(): a new descriptor in the current team for \a team's
	   \a targetFD, sharing its open file description; close-on-exec as
	   \a openFlags says. \a allowed (the caller's permission check) runs
	   after the descriptor was taken; false is B_NOT_ALLOWED */


#ifdef __cplusplus
}
#endif


#endif	/* _KERNEL_PIDFD_H */
