/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	Process descriptors (pidfds): a file descriptor that refers to one team,
	as Linux's pidfd_open(2) and FreeBSD's procdesc(4) do (Renga, roadmap
	F-69, decision A-8, and Renguin R4; docs/design/renguin-security-model.md
	section 4.5). The native user API is in libroot (<sys/pidfd.h>,
	waitid(P_PIDFD)); Renguin offers the same object to Linux programs.

	The model is FreeBSD's sys/kern/sys_procdesc.c (BSD-2-Clause): a
	descriptor type of its own that keeps the process's identity and an
	"exited" state, select()able for reading once the process is gone. No
	FreeBSD code is copied: Haiku's descriptors, its team watchers
	(start_watching_team()) and its select pools differ, and procdesc's
	parts that make a process descriptor-owned (pdfork(), PD_DAEMON, the
	kill on last close) are not Linux's semantics, which are what ports
	expect. Behaviour, as on Linux:
	 - the descriptor is readable (POLLIN, select() read, EPOLLIN) once the
	   team has exited, whether or not it has been waited for;
	 - read() and write() fail with EINVAL;
	 - pidfd_send_signal() sends to the team (ESRCH once it has exited, never
	   to a later team with the same ID); with a siginfo, sending to another
	   team needs a code a user could send (EPERM otherwise);
	 - pidfd_getfd() duplicates one of the team's descriptors into the
	   caller, close-on-exec, sharing the open file description; it needs the
	   right to debug the team (Haiku's rule: the same user, or root), and is
	   never allowed on the kernel team;
	 - waitid(P_PIDFD) waits for the team when it is the caller's child
	   (libroot); with O_NONBLOCK on the descriptor a wait for a running
	   child fails with EAGAIN.

	Team IDs are never reused while Haiku's 31-bit counter has not wrapped,
	and the descriptor also records the team's exit itself, so a descriptor
	never names a later team.
*/


#include <fcntl.h>
#include <new>
#include <string.h>
#include <sys/stat.h>

#include <fs/fd.h>
#include <fs/select_sync_pool.h>
#include <kernel.h>
#include <ksignal.h>
#include <lock.h>
#include <pidfd.h>
#include <signalfd.h>
#include <syscalls.h>
#include <team.h>
#include <thread.h>
#include <util/AutoLock.h>
#include <util/ThreadAutoLock.h>
#include <AutoDeleterDrivers.h>
#include <vfs.h>
#include <wait_for_objects.h>


struct PidFD {
	int32				refs;		// the descriptor's and the watcher's
	mutex				lock;
	team_id				team;
	bool				exited;
	select_sync_pool*	selectPool;

	PidFD(team_id team)
		:
		refs(1),
		team(team),
		exited(false),
		selectPool(NULL)
	{
		mutex_init(&lock, "pidfd");
	}

	~PidFD()
	{
		delete_select_sync_pool(selectPool);
		mutex_destroy(&lock);
	}

	void Acquire()
	{
		atomic_add(&refs, 1);
	}

	void Release()
	{
		if (atomic_add(&refs, -1) == 1)
			delete this;
	}

	//! Whether the team has exited; the lock is held.
	bool ExitedLocked()
	{
		if (exited)
			return true;
		// The team leaves the team table (team_remove_team()) before its
		// watchers run (team_delete_team()), and a parent may have waited
		// for it in between: a team that cannot be found has exited.
		Team* object = Team::Get(team);
		if (object == NULL)
			return exited = true;
		bool dead = object->state >= TEAM_STATE_DEATH;
		object->ReleaseReference();
		return dead;
	}
};


//! Team watcher hook: the team is gone (team_delete_team()).
static void
pidfd_team_gone(team_id team, void* data)
{
	PidFD* pidfd = (PidFD*)data;
	{
		MutexLocker locker(pidfd->lock);
		pidfd->exited = true;
		notify_select_event_pool(pidfd->selectPool, B_SELECT_READ);
	}
	pidfd->Release();
}


static status_t
pidfd_close(file_descriptor* descriptor)
{
	return B_OK;
}


static void
pidfd_free(file_descriptor* descriptor)
{
	PidFD* pidfd = (PidFD*)descriptor->cookie;
	// The watcher holds a reference of its own. If it is still installed,
	// remove it and drop that reference here; otherwise the hook has run
	// or is running (the team is no longer in the team table) and drops it.
	if (stop_watching_team(pidfd->team, &pidfd_team_gone, pidfd) == B_OK)
		pidfd->Release();
	pidfd->Release();
}


static status_t
pidfd_set_flags(file_descriptor* descriptor, int flags)
{
	return B_OK;
}


static status_t
pidfd_select(file_descriptor* descriptor, uint8 event, selectsync* sync)
{
	PidFD* pidfd = (PidFD*)descriptor->cookie;
	MutexLocker locker(pidfd->lock);

	status_t status = add_select_sync_pool_entry(&pidfd->selectPool, sync,
		event);
	if (status != B_OK)
		return status;

	if (event == B_SELECT_READ && pidfd->ExitedLocked())
		return notify_select_event(sync, event);
	return B_OK;
}


static status_t
pidfd_deselect(file_descriptor* descriptor, uint8 event, selectsync* sync)
{
	PidFD* pidfd = (PidFD*)descriptor->cookie;
	MutexLocker locker(pidfd->lock);
	remove_select_sync_pool_entry(&pidfd->selectPool, sync, event);
	return B_OK;
}


static status_t
pidfd_read_stat(file_descriptor* descriptor, struct stat* st)
{
	// Linux 6.1's anonymous inode: mode 0600 without a file type (6.9's
	// pidfs says S_IFREG; epoll refuses regular files here), the inode
	// number the team's
	PidFD* pidfd = (PidFD*)descriptor->cookie;
	memset(st, 0, sizeof(*st));
	st->st_mode = S_IRUSR | S_IWUSR;
	st->st_nlink = 1;
	st->st_ino = pidfd->team;
	st->st_blksize = 4096;
	return B_OK;
}


static struct fd_ops sPidFDOps = {
	&pidfd_close,
	&pidfd_free,
	NULL,	// read: EINVAL, as Linux
	NULL,	// write
	NULL,	// readv
	NULL,	// writev
	NULL,	// seek
	NULL,	// ioctl
	&pidfd_set_flags,
	&pidfd_select,
	&pidfd_deselect,
	NULL,	// read_dir
	NULL,	// rewind_dir
	&pidfd_read_stat,
	NULL,	// write_stat
};


//	#pragma mark - kernel API


bool
pidfd_is_descriptor(struct file_descriptor* descriptor)
{
	return descriptor != NULL && descriptor->ops == &sPidFDOps;
}


/*!	\a exitedOK: the caller knows \a team existed (its own child, just made,
	or a dead child it has not waited for yet); if the team is already gone,
	the descriptor is made exited instead of failing (Linux: a pidfd of a
	zombie). R4 review, finding 6.
*/
int
pidfd_create(team_id team, int openFlags, bool kernel, bool exitedOK)
{
	if ((openFlags & ~(O_CLOEXEC | O_CLOFORK | O_NONBLOCK)) != 0)
		return B_BAD_VALUE;
	if (team <= 0)
		return B_BAD_TEAM_ID;

	PidFD* pidfd = new(std::nothrow) PidFD(team);
	if (pidfd == NULL)
		return B_NO_MEMORY;

	// The watcher's reference; a team that is already gone gives an
	// exited descriptor (Linux: pidfd_open() of a zombie succeeds), but one
	// that never existed is ESRCH.
	pidfd->Acquire();
	status_t status = start_watching_team(team, &pidfd_team_gone, pidfd);
	bool watching = status == B_OK;
	if (!watching) {
		pidfd->Release();
		if (!exitedOK) {
			delete pidfd;
			return B_BAD_TEAM_ID;
		}
		pidfd->exited = true;
	}

	file_descriptor* descriptor = alloc_fd();
	if (descriptor == NULL) {
		if (watching
			&& stop_watching_team(team, &pidfd_team_gone, pidfd) == B_OK) {
			pidfd->Release();
		}
		pidfd->Release();
		return B_NO_MEMORY;
	}
	descriptor->ops = &sPidFDOps;
	descriptor->cookie = pidfd;
	descriptor->open_mode = O_RDWR | (openFlags & O_NONBLOCK);

	io_context* context = get_current_io_context(kernel);
	rw_lock_write_lock(&context->lock);
	int fd = new_fd(context, descriptor);
	if (fd < 0) {
		rw_lock_write_unlock(&context->lock);
		// put_fd() frees the cookie through pidfd_free()
		put_fd(descriptor);
		return fd;
	}
	fd_set_close_on_exec(context, fd, (openFlags & O_CLOEXEC) != 0);
	fd_set_close_on_fork(context, fd, (openFlags & O_CLOFORK) != 0);
	rw_lock_write_unlock(&context->lock);
	return fd;
}


status_t
pidfd_get_team(int fd, bool kernel, team_id* _team, bool* _exited,
	int* _openMode)
{
	FileDescriptorPutter descriptor(get_fd(get_current_io_context(kernel),
		fd));
	if (!descriptor.IsSet())
		return B_FILE_ERROR;
	if (descriptor->ops != &sPidFDOps)
		return B_BAD_VALUE;
	PidFD* pidfd = (PidFD*)descriptor->cookie;
	if (_team != NULL)
		*_team = pidfd->team;
	if (_exited != NULL) {
		MutexLocker locker(pidfd->lock);
		*_exited = pidfd->ExitedLocked();
	}
	if (_openMode != NULL)
		*_openMode = descriptor->open_mode;
	return B_OK;
}


//! Whether \a team (alive) is a dead child of the current team (a zombie)
static bool
is_dead_child(team_id child)
{
	Team* team = thread_get_current_thread()->team;
	TeamLocker teamLocker(team);
	for (JobControlEntryList::Iterator it
			= team->dead_children.entries.GetIterator();
			job_control_entry* entry = it.Next();) {
		if (entry->thread == child)
			return true;
	}
	return false;
}


/*!	pidfd_open() of \a team, for native programs and personalities: a
	descriptor of a live team, or (R4 review, finding 6) an exited one of a
	dead child of the caller that has not been waited for (Linux: any
	zombie; Haiku keeps them per parent, so another parent's zombie is
	ESRCH). B_BAD_VALUE for a thread that is no team, B_BAD_TEAM_ID for
	nothing.
*/
int
pidfd_open_team(team_id teamID, int openFlags)
{
	Team* team = Team::Get(teamID);
	if (team != NULL) {
		team->ReleaseReference();
		// it existed a moment ago: if its watcher cannot be installed now,
		// it has exited in between, and the descriptor is made exited
		// (review fix round 2)
		return pidfd_create(teamID, openFlags, false, true);
	}
	if (is_dead_child(teamID))
		return pidfd_create(teamID, openFlags, false, true);
	Thread* thread = Thread::Get(teamID);
	if (thread != NULL) {
		thread->ReleaseReference();
		return B_BAD_VALUE;
	}
	return B_BAD_TEAM_ID;
}


/*!	\a allowed (the caller's permission check) is called after the
	descriptor has been taken from the team's table, with no lock held;
	the callbacks lock the team themselves to read its credentials (R4
	review, finding 5: a credential change or an exec between the caller's
	first check and the take is seen; one after the take is as on Linux,
	whose pidfd_getfd() also checks before it installs). false is
	B_NOT_ALLOWED.
*/
int
pidfd_copy_team_fd(team_id teamID, int targetFD, int openFlags,
	bool (*allowed)(Team* team, void* cookie), void* cookie)
{
	if (teamID == team_get_kernel_team_id())
		return B_NOT_ALLOWED;
	Team* team = Team::Get(teamID);
	if (team == NULL)
		return B_BAD_TEAM_ID;
	BReference<Team> teamReference(team, true);
	{
		// a fork()ed team stays TEAM_STATE_BIRTH until it executes
		TeamLocker teamLocker(team);
		if (team->state >= TEAM_STATE_SHUTDOWN || team->io_context == NULL)
			return B_BAD_TEAM_ID;
	}

	// the team's I/O context lives as long as the Team object (~Team).
	// The descriptor is kept open until it has its new slot: if the team
	// closed targetFD meanwhile, new_fd() would take its open count from 0
	// to 1 and its close hooks would run twice (as in dup_foreign_fd()
	// before upstream c828ab397b).
	FileDescriptorPutter descriptor(get_open_fd(team->io_context, targetFD));
	if (!descriptor.IsSet())
		return B_FILE_ERROR;
	if (allowed != NULL && !allowed(team, cookie)) {
		close_fd(team->io_context, descriptor.Get());
		return B_NOT_ALLOWED;
	}

	file_descriptor* kept = descriptor.Get();
	io_context* context = get_current_io_context(false);
	rw_lock_write_lock(&context->lock);
	int fd = new_fd(context, descriptor.Get());
	if (fd >= 0) {
		descriptor.Detach();
		fd_set_close_on_exec(context, fd, (openFlags & O_CLOEXEC) != 0);
		fd_set_close_on_fork(context, fd, (openFlags & O_CLOFORK) != 0);
	}
	rw_lock_write_unlock(&context->lock);
	// the extra open count taken above; the slot (or, on failure, the
	// putter) keeps its reference
	close_fd(team->io_context, kept);
	return fd;
}


//	#pragma mark - system calls


/*!	pidfd_open(): \a flags is 0 or PIDFD_NONBLOCK (O_NONBLOCK). The
	descriptor is always close-on-exec, as on Linux. Only a team's ID names
	it (Linux: a thread that is not a thread group leader is EINVAL).
*/
int
_user_pidfd_open(pid_t pid, uint32 flags)
{
	if ((flags & ~(uint32)O_NONBLOCK) != 0 || pid <= 0)
		return B_BAD_VALUE;
	// a thread's ID is EINVAL, as Linux 6.1 says for a thread that leads no
	// thread group; a zombie child gives an exited descriptor
	int fd = pidfd_open_team(pid, O_CLOEXEC | (int)(flags & O_NONBLOCK));
	return fd == B_BAD_TEAM_ID ? ESRCH : fd;
}


status_t
_user_pidfd_send_signal(int fd, int signalNumber, const siginfo_t* userInfo,
	uint32 flags)
{
	if (flags != 0)
		return B_BAD_VALUE;
	if (signalNumber < 0 || signalNumber > MAX_SIGNAL_NUMBER)
		return B_BAD_VALUE;

	team_id team;
	bool exited;
	status_t status = pidfd_get_team(fd, false, &team, &exited, NULL);
	if (status != B_OK)
		return status == B_BAD_VALUE ? B_FILE_ERROR : status;
	if (exited)
		return ESRCH;

	Thread* current = thread_get_current_thread();
	int32 code = SI_USER;
	union sigval value;
	value.sival_ptr = NULL;
	if (userInfo != NULL) {
		siginfo_t info;
		if (!IS_USER_ADDRESS(userInfo)
			|| user_memcpy(&info, userInfo, sizeof(info)) != B_OK) {
			return B_BAD_ADDRESS;
		}
		if (info.si_signo != signalNumber)
			return B_BAD_VALUE;
		// As Linux's pidfd_send_signal(): to another process, only codes
		// a user may send (sigqueue()'s, or negative ones)
		if (team != current->team->id && info.si_code != SI_QUEUE
			&& info.si_code >= 0) {
			return EPERM;
		}
		code = info.si_code;
		value = info.si_value;
	}

	Signal signal(signalNumber, code, B_OK, current->team->id);
	signal.SetUserValue(value);
	status = send_signal_to_team_id(team, signal, B_CHECK_PERMISSION
		| (userInfo != NULL ? SIGNAL_FLAG_QUEUING_REQUIRED : 0));
	signalfd_flush_notifications();
	return status == B_BAD_TEAM_ID ? ESRCH : status;
}


/*!	Haiku's rule of who may debug whom, checked with the descriptor taken
	(pidfd_copy_team_fd()): root, or the user of all of the team's IDs.
*/
static bool
may_debug_team(Team* team, void* cookie)
{
	Team* current = thread_get_current_thread()->team;
	if (team == current)
		return true;
	uid_t uid;
	gid_t gid;
	{
		TeamLocker teamLocker(current);
		uid = current->effective_uid;
		gid = current->effective_gid;
	}
	if (uid == 0)
		return true;
	TeamLocker teamLocker(team);
	return team->real_uid == uid && team->effective_uid == uid
		&& team->saved_set_uid == uid && team->real_gid == gid
		&& team->effective_gid == gid && team->saved_set_gid == gid;
}


/*!	pidfd_getfd(): \a flags must be 0. The caller needs the right to debug
	the team: root, or the user of all of its IDs (Linux's
	PTRACE_MODE_ATTACH_REALCREDS, with Haiku's rule of who may debug whom).
*/
int
_user_pidfd_getfd(int pidfd, int targetFD, uint32 flags)
{
	if (flags != 0 || targetFD < 0)
		return B_BAD_VALUE;

	team_id teamID;
	bool exited;
	status_t status = pidfd_get_team(pidfd, false, &teamID, &exited, NULL);
	if (status != B_OK)
		return status == B_BAD_VALUE ? B_FILE_ERROR : status;
	if (exited)
		return ESRCH;
	if (teamID == team_get_kernel_team_id())
		return EPERM;

	int fd = pidfd_copy_team_fd(teamID, targetFD, O_CLOEXEC,
		&may_debug_team, NULL);
	if (fd == B_NOT_ALLOWED)
		return EPERM;
	return fd == B_BAD_TEAM_ID ? ESRCH : fd;
}


/*!	The team ID \a fd refers to (glibc's pidfd_getpid(), libroot's
	waitid(P_PIDFD)). **Deviation:** Linux gives ESRCH once the process has
	been waited for; Haiku cannot tell a waited-for team from one whose
	parent has not waited yet, so the ID is returned as long as the
	descriptor is open (it is never another team's, see above).
*/
pid_t
_user_pidfd_get_pid(int fd)
{
	team_id team;
	status_t status = pidfd_get_team(fd, false, &team, NULL, NULL);
	if (status != B_OK)
		return status == B_BAD_VALUE ? B_FILE_ERROR : status;
	return team;
}
