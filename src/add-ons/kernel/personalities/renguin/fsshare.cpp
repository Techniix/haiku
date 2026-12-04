/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * clone(CLONE_FS) for a new process (batch 17, R6;
 * docs/design/renguin-security-model.md section 4.3): the parent and the
 * child share their file system information, Linux's fs_struct: the root
 * (chroot()), the working directory and the umask. Chromium's sandbox needs
 * it (sandbox/linux/services/credentials.cc, ChrootToSafeEmptyDir(): a
 * clone(CLONE_FS) child chroot()s to /proc/self/fdinfo/ and chdir("/")s,
 * then ends; its parent, the zygote, is left in that root).
 *
 * Haiku keeps the root and the working directory per team (the I/O
 * context), so the share is a record both teams hold: a team that changes
 * one of them (chroot(), chdir(), fchdir(), umask()) puts what it has now
 * into the record and bumps its generation; every other team of the share
 * takes the record over at the entry of its next system call
 * (renguin_fs_share_apply(), a load and a compare otherwise). A team in a
 * system call meanwhile (the zygote waits in wait4() for the child) sees the
 * change when that call returns to the program, which is all a program can
 * tell apart: no system call of it ran in between.
 *
 * A share ends for a team at its execve() (the team data is made anew;
 * Linux keeps the fs_struct shared across exec, which nothing in the
 * targets uses: posix_spawn() and vfork() do not pass CLONE_FS), at its
 * end, at unshare() with CLONE_FS, given or implied by CLONE_NEWUSER or
 * CLONE_NEWNS (as Linux's unshare_fs(); review of PR #109, finding 2), and
 * at setns() into a mount namespace or back to the first table (Linux
 * refuses a shared fs_struct there with EINVAL; here the caller leaves).
 * setns() into a user namespace is EINVAL while shared, as on Linux.
 * A team moves into another mount namespace only while single-threaded
 * (finding 1); otherwise, and in the other cases that cannot be taken
 * over, it is killed and the call that found the change does not run
 * (finding 3). The working directory is handed over by vnode.
 * The deviations are listed in section 7.
 *
 * Reuse (rule M-6): FreeBSD's Linuxulator maps CLONE_FS onto rfork(RFFDG
 * off)'s shared filedesc (sys/compat/linux/linux_fork.c), and NetBSD's onto
 * a shared cwdinfo (fork1(FORK_SHARECWD)); both share a structure the
 * kernel already has per process. Haiku has none to share between teams,
 * so the record here is written for Renguin; no code is copied.
 */


#include "renguin.h"
#include "linux_defs.h"

#include <stdlib.h>
#include <string.h>

#include <KernelExport.h>

#include <fcntl.h>

#include <AutoDeleter.h>
#include <kernel.h>
#include <team.h>
#include <thread.h>
#include <ksignal.h>
#include <syscalls.h>
#include <util/AutoLock.h>
#include <vfs.h>


struct renguin_fs_share {
	int32			refs;
	int32			generation;		// bumped by each change, under lock
	mutex			lock;
	// the state, as the last team that changed it left it
	bool			valid;			// false until the first change
	bool			have_linux_root;
	dev_t			root_device;
	ino_t			root_node;
	char			root[B_PATH_NAME_LENGTH];	// first-table chroot()
	struct renguin_mntns* mntns;	// a reference; NULL: the first table
	struct vnode*	ns_root;		// root position in it (a reference)
	int32			ns_root_mount;
	struct vnode*	cwd;			// a reference, or NULL
	uint32			cwd_flags;
	uint32			umask;
};


static void
clear_state(renguin_fs_share* share)
{
	renguin_mntns_put(share->mntns);
	if (share->ns_root != NULL)
		vfs_put_vnode(share->ns_root);
	if (share->cwd != NULL)
		vfs_put_vnode(share->cwd);
	share->mntns = NULL;
	share->ns_root = NULL;
	share->cwd = NULL;
	share->valid = false;
}


static renguin_fs_share*
share_new()
{
	renguin_fs_share* share = (renguin_fs_share*)calloc(1,
		sizeof(renguin_fs_share));
	if (share == NULL)
		return NULL;
	share->refs = 1;
	mutex_init(&share->lock, "renguin fs share");
	return share;
}


void
renguin_fs_share_put(renguin_fs_share* share)
{
	if (share == NULL || atomic_add(&share->refs, -1) != 1)
		return;
	clear_state(share);
	mutex_destroy(&share->lock);
	free(share);
}


/*!	clone(CLONE_FS), before the fork (exec.cpp): the calling team gets a
	share if it has none, so that the fork hook cannot fail on it.
*/
status_t
renguin_fs_share_prepare()
{
	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return B_BAD_VALUE;
	MutexLocker locker(data->lock);
	if (data->fs_share != NULL)
		return B_OK;
	renguin_fs_share* share = share_new();
	if (share == NULL)
		return B_NO_MEMORY;
	data->fs_share_seen = 0;
	data->fs_share = share;
	return B_OK;
}


/*!	The fork hook's part (exec.cpp): \a child is the new team's data (a
	copy of the parent's, \a parent, whose share pointer it copied without
	a reference). Without CLONE_FS the child has no share; with it, the
	child joins the parent's (renguin_fs_share_prepare() made it).
*/
void
renguin_fs_share_forked(renguin_team* parent, renguin_team* child,
	bool cloneFS)
{
	child->fs_share = NULL;
	child->fs_share_seen = 0;
	renguin_fs_share* share = parent->fs_share;
	if (!cloneFS || share == NULL)
		return;
	atomic_add(&share->refs, 1);
	child->fs_share = share;
	child->fs_share_seen = atomic_get(&share->generation);
}


//! The team whose data is \a data leaves its share (exec, end, unshare).
void
renguin_fs_share_leave(renguin_team* data)
{
	renguin_fs_share* share = data->fs_share;
	data->fs_share = NULL;
	renguin_fs_share_put(share);
}


/*!	The calling team changed its root, working directory or umask: the
	other teams of its share take it over at their next system call.
*/
void
renguin_fs_share_changed()
{
	renguin_team* data = renguin_current_team();
	if (data == NULL || data->fs_share == NULL)
		return;
	renguin_fs_share* share = data->fs_share;

	renguin_mntns* ns;
	struct vnode* nsRoot;
	int32 nsRootMount;
	uint32 cwdFlags;
	renguin_mntns_fs_snapshot(&ns, &nsRoot, &nsRootMount, &cwdFlags);
	struct vnode* cwd = NULL;
	dev_t cwdDevice;
	ino_t cwdNode;
	if (vfs_get_cwd(&cwdDevice, &cwdNode) == B_OK
		&& vfs_get_vnode(cwdDevice, cwdNode, true, &cwd) != B_OK) {
		cwd = NULL;
	}

	MutexLocker locker(share->lock);
	clear_state(share);
	{
		MutexLocker dataLocker(data->lock);
		share->have_linux_root = data->have_linux_root;
		share->root_device = data->root_device;
		share->root_node = data->root_node;
		strlcpy(share->root, data->root, sizeof(share->root));
		share->umask = data->umask;
	}
	share->mntns = ns;
	share->ns_root = nsRoot;
	share->ns_root_mount = nsRootMount;
	share->cwd = cwd;
	share->cwd_flags = cwdFlags;
	share->valid = true;
	int32 generation = atomic_add(&share->generation, 1) + 1;
	atomic_set(&data->fs_share_seen, generation);
}


/*!	Fail closed (rule 2.1): a team that cannot take the shared state over
	is ended, since its program counts on the new root or working
	directory. Returns \a status.
*/
static status_t
fail(status_t status)
{
	team_id team = thread_get_current_thread()->team->id;
	dprintf("renguin: team %" B_PRId32 ": could not take over the file "
		"system information of its clone(CLONE_FS) share (%s); killed\n",
		team, strerror(status));
	Signal signal(SIGKILL, SI_USER, B_OK, team_get_kernel_team_id());
	send_signal_to_team_id(team, signal, 0);
	return status;
}


/*!	At the entry of each system call (syscall.cpp), when the share's
	generation is not the one the team last saw: the team takes over the
	shared state. One thread of the team does it; another thread entering
	at the same time goes on with the old state, as it would have had it
	entered a moment earlier.

	Review of PR #109, finding 3: B_OK, or an error after which the team is
	being killed and the call that brought it here must not run (the caller
	skips it). Nothing is half taken over: the cases that cannot be (a team
	in a mount namespace offered the first table's state, finding 4; a
	multi-threaded team offered another namespace, finding 1) are refused
	before anything changes; the working directory is set by vnode.
*/
status_t
renguin_fs_share_apply(renguin_team* data)
{
	renguin_fs_share* share = data->fs_share;
	int32 seen = atomic_get(&data->fs_share_seen);
	int32 generation = atomic_get(&share->generation);
	if (seen == generation
		|| atomic_test_and_set(&data->fs_share_seen, generation, seen)
			!= seen) {
		return B_OK;
	}

	renguin_mntns* ns;
	struct vnode* nsRoot;
	struct vnode* cwd;
	int32 nsRootMount;
	uint32 cwdFlags;
	bool haveLinuxRoot;
	dev_t rootDevice;
	ino_t rootNode;
	uint32 umask;
	char* root = (char*)malloc(B_PATH_NAME_LENGTH);
	if (root == NULL)
		return fail(B_NO_MEMORY);
	MemoryDeleter rootDeleter(root);
	{
		MutexLocker locker(share->lock);
		if (!share->valid)
			return B_OK;
		ns = renguin_mntns_acquire(share->mntns);
		nsRoot = share->ns_root;
		if (nsRoot != NULL)
			vfs_acquire_vnode(nsRoot);
		cwd = share->cwd;
		if (cwd != NULL)
			vfs_acquire_vnode(cwd);
		nsRootMount = share->ns_root_mount;
		cwdFlags = share->cwd_flags;
		haveLinuxRoot = share->have_linux_root;
		rootDevice = share->root_device;
		rootNode = share->root_node;
		strlcpy(root, share->root, B_PATH_NAME_LENGTH);
		umask = share->umask;
	}

	// finding 4: a team in a mount namespace never goes back to the first
	// table this way (unshare() and setns() leave the share); refused
	status_t status = ns == NULL && data->mntns != NULL ? B_NOT_ALLOWED
		: renguin_mntns_fs_adopt(ns, nsRoot, nsRootMount, cwd, cwdFlags);
	if (status == B_OK) {
		MutexLocker dataLocker(data->lock);
		if (ns == NULL) {
			data->have_linux_root = haveLinuxRoot;
			data->root_device = rootDevice;
			data->root_node = rootNode;
			strlcpy(data->root, root, sizeof(data->root));
		} else
			data->root[0] = '\0';
		data->umask = umask;
	}
	renguin_mntns_put(ns);
	if (nsRoot != NULL)
		vfs_put_vnode(nsRoot);
	if (cwd != NULL)
		vfs_put_vnode(cwd);
	return status == B_OK ? B_OK : fail(status);
}


//! Whether \a data's file system information is shared with another team
//! (setns() into a user namespace refuses that, as Linux's userns_install()).
bool
renguin_fs_share_shared(renguin_team* data)
{
	return data->fs_share != NULL && atomic_get(&data->fs_share->refs) > 1;
}
