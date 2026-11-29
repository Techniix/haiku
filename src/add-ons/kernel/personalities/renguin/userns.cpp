/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * User namespaces and their ID maps (batch 17, R2;
 * docs/design/renguin-security-model.md sections 4.1 and 4.2).
 *
 * Reuse (rule M-6): FreeBSD's Linuxulator has no user namespaces: unshare
 * and setns are DUMMY() stubs (ENOSYS) in sys/compat/linux/linux_dummy.c,
 * and its clone() passes the other CLONE_NEW* flags by unchecked (only
 * clone3()'s CLONE_NEWTIME is refused, linux_fork.c; FreeBSD 493c84741c45),
 * so there was nothing MIT- or BSD-licensed to adapt. gVisor's pkg/sentry/kernel/auth
 * (Apache-2.0, Go) models the same thing in user space and cannot be used
 * in a kernel module. The semantics are Linux 6.1's, written from
 * kernel/user_namespace.c (create_user_ns(), map_write(),
 * new_idmap_permitted(), verify_root_map(), mappings_overlap(),
 * proc_setgroups_write(), userns_install()), kernel/nsproxy.c (setns()),
 * kernel/fork.c (unshare(), copy_process()), security/commoncap.c
 * (cap_capable(), cap_bprm_creds_from_file(), cap_emulate_setxuid()) and
 * fs/exec.c (bprm_fill_uid()); no Linux code is copied.
 *
 * Kernel IDs. Haiku's credentials (Team::real_uid and the rest) are the
 * kernel IDs, Linux's kuid_t and kgid_t: nothing here changes them, so a
 * team's power over Haiku's files and teams stays that of its host IDs
 * (section 4.2, "On the host"). A namespace's maps store their outer IDs
 * as host IDs, as Linux's store kernel IDs (map_write() converts the
 * written ones through the parent's map). The first namespace's view is
 * the batch 11 one: identity, except that a team started as the normal
 * user (renguin_team::as_user) sees host ID 0 as 1000. That view is the
 * reader's, as before; inside any other namespace it plays no part.
 *
 * Capabilities are bookkeeping, as they were (section 1, "Haiku's base"):
 * a capability inside a namespace is used only by Renguin's own checks
 * (the map files, setns(), seccomp's install rule, setuid() & co.), never
 * by a native one.
 *
 * Map and setgroups files opened for writing, and ns/user descriptors,
 * are snapshot files like the rest of Renguin's /proc (procfs.cpp), opened
 * read-only, so that no write path Renguin does not intercept reaches
 * them (a write() it does not handle fails with EBADF: fail closed, rule
 * 2.1). A table of handles (below) knows each one by its unlinked file's
 * node and creation time and carries what Linux keeps with the open
 * file: the namespace and the opener's credentials (f_cred).
 */


#include "renguin.h"
#include "linux_defs.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <KernelExport.h>

#include <fcntl.h>
#include <sys/stat.h>

#include <kernel.h>
#include <syscalls.h>
#include <team.h>
#include <thread.h>
#include <util/AutoLock.h>
#include <util/ThreadAutoLock.h>
#include <vfs.h>


#define LX_CLONE_VM				0x00000100
#define LX_CLONE_FS				0x00000200
#define LX_CLONE_FILES			0x00000400
#define LX_CLONE_SIGHAND		0x00000800
#define LX_CLONE_THREAD			0x00010000
#define LX_CLONE_NEWNS			0x00020000
#define LX_CLONE_SYSVSEM		0x00040000
#define LX_CLONE_NEWTIME		0x00000080
#define LX_CLONE_NEWCGROUP		0x02000000
#define LX_CLONE_NEWUTS			0x04000000
#define LX_CLONE_NEWIPC			0x08000000
#define LX_CLONE_NEWUSER		0x10000000
#define LX_CLONE_NEWPID			0x20000000
#define LX_CLONE_NEWNET			0x40000000

#define LX_ENOSPC				28
#define LX_CAP_SETGID			6
#define LX_CAP_SETUID			7
#define LX_CAP_SYS_PTRACE		19
#define LX_CAP_SYS_ADMIN		21
#define LX_CAP_SETFCAP			31

#define LX_SECBIT_NOROOT		(1u << 0)
#define LX_SECBIT_KEEP_CAPS		(1u << 4)

static const uint32 kOverflowID = 65534;	// /proc/sys/kernel/overflowuid
static const uint32 kMaxExtents = 340;		// UID_GID_MAP_MAX_EXTENTS
static const int32 kMaxLevel = 32;			// create_user_ns(): level > 32
static const uint32 kInitInode = 0xeffffffd;	// PROC_USER_INIT_INO
static const uint32 kFirstInode = 0xf0000000;	// PROC_DYNAMIC_FIRST
static const dev_t kNsfsDevice = (dev_t)0x6e736673;	// "nsfs"
static const int32 kMaxHandles = 64;
static const uint32 kLinuxUserID = 1000;	// process.cpp's batch 11 view


struct id_extent {
	uint32	first;		// inside the namespace
	uint32	lower;		// host ID (Linux's kernel ID)
	uint32	count;
};

struct id_map {
	uint32		count;
	id_extent	extents[kMaxExtents];
};

struct renguin_userns {
	int32			refs;
	renguin_userns*	parent;		// NULL for the first
	int32			level;		// 0 for the first
	uint32			owner;		// host IDs of its creator's effective IDs
	uint32			group;
	uint32			inode;		// /proc/<pid>/ns/user "user:[inode]"
	bool			parent_could_setfcap;
		// its creator had CAP_SETFCAP (verify_root_map())
	int32			setgroups_allowed;	// USERNS_SETGROUPS_ALLOWED
	id_map*			uid_map;	// written once, published with release
	id_map*			gid_map;	// ordering; NULL until then
};

// The first namespace: its maps are the identity ("0 0 4294967295"), seen
// through the reader's batch 11 view.
static renguin_userns sInitUserNS = {
	1, NULL, 0, 0, 0, kInitInode, true, 1, NULL, NULL
};

// Linux's userns_state_mutex: map writes and setgroups.
static mutex sStateLock = MUTEX_INITIALIZER("renguin userns state");
static int32 sNextInode = 0;


static inline renguin_userns*
real_ns(renguin_userns* ns)
{
	return ns != NULL ? ns : &sInitUserNS;
}


renguin_userns*
renguin_userns_acquire(renguin_userns* ns)
{
	if (ns != NULL && ns != &sInitUserNS)
		atomic_add(&ns->refs, 1);
	return ns;
}


void
renguin_userns_put(renguin_userns* ns)
{
	while (ns != NULL && ns != &sInitUserNS) {
		if (atomic_add(&ns->refs, -1) != 1)
			return;
		renguin_userns* parent = ns->parent;
		free(ns->uid_map);
		free(ns->gid_map);
		free(ns);
		ns = parent;
	}
}


static inline const id_map*
published(id_map* const* map)
{
	return __atomic_load_n(map, __ATOMIC_ACQUIRE);
}


// #pragma mark - membership


/*!	Which namespace each team is in, for the teams in one other than the
	first. The list holds the reference. Keyed by team ID, it survives a
	Linux team's exec (whose data is freed and made anew); an entry goes
	when its team dies or leaves the personality (renguin_team_released()).
	Other teams (/proc/<pid>/uid_map, ns/user) read it under the lock and
	take a reference, never the team's own data.
*/
struct userns_member {
	userns_member*	next;
	team_id			team;
	renguin_userns*	ns;
};

static mutex sMembersLock = MUTEX_INITIALIZER("renguin userns members");
static userns_member* sMembers = NULL;


renguin_userns*
renguin_userns_member(team_id team)
{
	MutexLocker locker(sMembersLock);
	for (userns_member* member = sMembers; member != NULL;
			member = member->next) {
		if (member->team == team)
			return member->ns;
	}
	return NULL;
}


renguin_userns*
renguin_team_userns(team_id team)
{
	MutexLocker locker(sMembersLock);
	for (userns_member* member = sMembers; member != NULL;
			member = member->next) {
		if (member->team == team)
			return renguin_userns_acquire(member->ns);
	}
	return NULL;
}


//! \a team joins \a ns (NULL: the first), with a reference of its own.
static status_t
set_member(team_id team, renguin_userns* ns)
{
	if (ns == &sInitUserNS)
		ns = NULL;
	userns_member* fresh = NULL;
	if (ns != NULL) {
		fresh = (userns_member*)malloc(sizeof(userns_member));
		if (fresh == NULL)
			return B_NO_MEMORY;
		fresh->team = team;
		fresh->ns = renguin_userns_acquire(ns);
	}
	renguin_userns* old = NULL;
	userns_member* oldMember = NULL;
	{
		MutexLocker locker(sMembersLock);
		for (userns_member** link = &sMembers; *link != NULL;
				link = &(*link)->next) {
			if ((*link)->team == team) {
				oldMember = *link;
				*link = oldMember->next;
				break;
			}
		}
		if (fresh != NULL) {
			fresh->next = sMembers;
			sMembers = fresh;
		}
	}
	if (oldMember != NULL) {
		old = oldMember->ns;
		free(oldMember);
	}
	renguin_userns_put(old);
	return B_OK;
}


status_t
renguin_userns_forked(team_id child, renguin_userns* ns)
{
	return set_member(child, ns);
}


void
renguin_userns_team_gone(team_id team)
{
	set_member(team, NULL);
}


void
renguin_userns_init()
{
}


// #pragma mark - ID views


/*!	The first namespace's view of a host ID for a team whose batch 11 view
	is \a asUser.
*/
static inline uint32
init_up(bool asUser, uint32 hostID)
{
	return hostID == 0 && asUser ? kLinuxUserID : hostID;
}


//! An ID inside \a ns (not the first) for a host ID; false if unmapped.
static bool
map_up(const id_map* map, uint32 hostID, uint32* _id)
{
	if (map == NULL)
		return false;
	for (uint32 i = 0; i < map->count; i++) {
		const id_extent& extent = map->extents[i];
		if (hostID >= extent.lower && hostID - extent.lower < extent.count) {
			*_id = extent.first + (hostID - extent.lower);
			return true;
		}
	}
	return false;
}


/*!	The host IDs for \a count IDs from \a id inside a namespace whose map
	is \a map: all in one extent, as Linux's map_id_range_down().
*/
static bool
map_down(const id_map* map, uint32 id, uint32 count, uint32* _hostID)
{
	if (map == NULL)
		return false;
	for (uint32 i = 0; i < map->count; i++) {
		const id_extent& extent = map->extents[i];
		if (id >= extent.first && id - extent.first < extent.count
			&& count - 1 <= extent.count - 1 - (id - extent.first)) {
			*_hostID = extent.lower + (id - extent.first);
			return true;
		}
	}
	return false;
}


/*!	The first namespace's range down to host IDs. With the batch 11 view,
	1000 is host 0 and no Linux ID is host 0 itself; a range of more than
	one ID that holds either is not linear and is refused.
*/
static bool
init_down(bool asUser, uint32 id, uint32 count, uint32* _hostID)
{
	if (!asUser) {
		*_hostID = id;
		return true;
	}
	if (count == 1) {
		if (id == 0)
			return false;
		*_hostID = id == kLinuxUserID ? 0 : id;
		return true;
	}
	uint64 last = (uint64)id + count - 1;
	if (id == 0 || (id <= kLinuxUserID && last >= kLinuxUserID))
		return false;
	*_hostID = id;
	return true;
}


//! from_kuid() for a namespace and a batch 11 view (the first namespace's)
static bool
view(renguin_userns* ns, bool asUser, bool gid, uint32 hostID, uint32* _id)
{
	ns = real_ns(ns);
	if (ns == &sInitUserNS) {
		*_id = init_up(asUser, hostID);
		return true;
	}
	return map_up(published(gid ? &ns->gid_map : &ns->uid_map), hostID, _id);
}


//! make_kuid() for a range
static bool
down(renguin_userns* ns, bool asUser, bool gid, uint32 id, uint32 count,
	uint32* _hostID)
{
	ns = real_ns(ns);
	if (ns == &sInitUserNS)
		return init_down(asUser, id, count, _hostID);
	return map_down(published(gid ? &ns->gid_map : &ns->uid_map), id, count,
		_hostID);
}


uint32
renguin_userns_level(const renguin_team* data)
{
	return data != NULL ? real_ns(data->userns)->level : 0;
}


uint32
renguin_uid_view(const renguin_team* data, uint32 hostID)
{
	if (data == NULL || data->userns == NULL)
		return init_up(data != NULL && data->as_user, hostID);
	uint32 id;
	return view(data->userns, false, false, hostID, &id) ? id : kOverflowID;
}


uint32
renguin_gid_view(const renguin_team* data, uint32 hostID)
{
	if (data == NULL || data->userns == NULL)
		return init_up(data != NULL && data->as_user, hostID);
	uint32 id;
	return view(data->userns, false, true, hostID, &id) ? id : kOverflowID;
}


/*!	A Linux ID back to a host ID. In the first namespace this is the
	batch 11 conversion as before (1000 is host 0 for a normal-user team,
	everything else itself); in another, the map, and unmapped IDs fail.
*/
bool
renguin_uid_host(const renguin_team* data, uint32 linuxID, uint32* _hostID)
{
	if (data == NULL || data->userns == NULL) {
		*_hostID = linuxID == kLinuxUserID && data != NULL && data->as_user
			? 0 : linuxID;
		return true;
	}
	return down(data->userns, false, false, linuxID, 1, _hostID);
}


bool
renguin_gid_host(const renguin_team* data, uint32 linuxID, uint32* _hostID)
{
	if (data == NULL || data->userns == NULL) {
		*_hostID = linuxID == kLinuxUserID && data != NULL && data->as_user
			? 0 : linuxID;
		return true;
	}
	return down(data->userns, false, true, linuxID, 1, _hostID);
}


// #pragma mark - credentials


/*!	What Linux's capability checks look at: a team's namespace, its
	effective host IDs, and its effective set in its own namespace. Kept
	with a descriptor as the opener's credentials (f_cred), with a
	reference to the namespace.
*/
struct ns_creds {
	renguin_userns*	ns;			// never NULL: &sInitUserNS for the first
	uint32			euid;
	uint32			egid;
	uint64			effective;
	bool			as_user;
};


//! The calling team's, with a reference to its namespace.
static void
current_creds(ns_creds* out)
{
	Thread* thread = thread_get_current_thread();
	renguin_team* data = renguin_current_team();
	uint64 permitted, effective;
	renguin_current_capabilities(&permitted, &effective);
	out->effective = effective;
	out->as_user = data != NULL && data->as_user;
	{
		TeamLocker teamLocker(thread->team);
		out->euid = thread->team->effective_uid;
		out->egid = thread->team->effective_gid;
	}
	out->ns = data != NULL && data->userns != NULL
		? renguin_userns_acquire(data->userns) : &sInitUserNS;
}


static void
put_creds(ns_creds* c)
{
	renguin_userns_put(c->ns);
	c->ns = NULL;
}


//! Linux's cap_capable(): the credentials' capability over \a target.
static bool
capable(const ns_creds& c, renguin_userns* target, int capability)
{
	renguin_userns* ns = real_ns(target);
	for (;;) {
		if (ns == c.ns)
			return (c.effective & (1ULL << capability)) != 0;
		if (ns->level <= c.ns->level)
			return false;
		// the owner of a namespace, in its parent, has every capability
		// in it
		if (real_ns(ns->parent) == c.ns && ns->owner == c.euid)
			return true;
		ns = real_ns(ns->parent);
	}
}


bool
renguin_userns_capable(int capability, renguin_userns* ns)
{
	ns_creds c;
	current_creds(&c);
	bool result = capable(c, ns, capability);
	put_creds(&c);
	return result;
}


bool
renguin_userns_setgroups_allowed()
{
	renguin_team* data = renguin_current_team();
	if (data == NULL || data->userns == NULL)
		return true;
	renguin_userns* ns = data->userns;
	return published(&ns->gid_map) != NULL
		&& __atomic_load_n(&ns->setgroups_allowed, __ATOMIC_ACQUIRE) != 0;
}


// #pragma mark - creating and joining


static status_t
create_ns(const ns_creds& c, renguin_userns** _ns)
{
	// create_user_ns(), in its order
	if (c.ns->level > kMaxLevel)
		return -LX_ENOSPC;
	// The creator's IDs must be mapped in the parent (the first maps all).
	uint32 id;
	if (!view(c.ns, c.as_user, false, c.euid, &id)
		|| !view(c.ns, c.as_user, true, c.egid, &id)) {
		return -LX_EPERM;
	}
	renguin_userns* ns = (renguin_userns*)calloc(1, sizeof(renguin_userns));
	if (ns == NULL)
		return -LX_ENOMEM;
	ns->refs = 1;
	ns->parent = c.ns == &sInitUserNS ? NULL : renguin_userns_acquire(c.ns);
	ns->level = c.ns->level + 1;
	ns->owner = c.euid;
	ns->group = c.egid;
	ns->inode = kFirstInode + (uint32)atomic_add(&sNextInode, 1);
	ns->parent_could_setfcap = (c.effective & (1ULL << LX_CAP_SETFCAP)) != 0;
	ns->setgroups_allowed
		= __atomic_load_n(&c.ns->setgroups_allowed, __ATOMIC_ACQUIRE);
	*_ns = ns;
	return 0;
}


//! Linux's current_chrooted(): with one mount table (R3), a chroot() root.
static bool
chrooted(renguin_team* data)
{
	MutexLocker locker(data->lock);
	return data->root[0] != '\0';
}


/*!	The calling team (single-threaded, checked under its lock by the
	caller) moves into \a ns: set_cred_user_ns() gives it the full set
	there, a full bounding set, no inheritable ones and the default secure
	bits; its confinement is namespaced from now on (rule 2.5, section
	6.2).
*/
static status_t
enter_ns(renguin_team* data, renguin_userns* ns)
{
	Thread* thread = thread_get_current_thread();
	status_t status = set_member(thread->team->id, ns);
	if (status != B_OK)
		return status;
	renguin_thread* threadData = renguin_current_thread_data(true);
	MutexLocker locker(data->lock);
	data->userns = ns == &sInitUserNS ? NULL : ns;
	data->ns_permitted = RENGUIN_ALL_CAPABILITIES;
	data->ns_effective = RENGUIN_ALL_CAPABILITIES;
	data->cap_bounding = RENGUIN_ALL_CAPABILITIES;
	data->cap_inheritable = 0;
	data->securebits = 0;
	data->initial_confinement.namespaced = true;
	if (threadData != NULL)
		threadData->confinement.namespaced = true;
	return B_OK;
}


status_t
renguin_userns_create_for_clone(renguin_userns** _ns)
{
	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return -LX_EINVAL;
	ns_creds c;
	current_creds(&c);
	status_t status = create_ns(c, _ns);
	if (status == 0 && chrooted(data)) {
		renguin_userns_put(*_ns);
		*_ns = NULL;
		status = -LX_EPERM;
	}
	put_creds(&c);
	return status;
}


void
renguin_userns_enter_new(renguin_team* child, Team* team)
{
	(void)team;
	child->ns_permitted = RENGUIN_ALL_CAPABILITIES;
	child->ns_effective = RENGUIN_ALL_CAPABILITIES;
	child->cap_bounding = RENGUIN_ALL_CAPABILITIES;
	child->cap_inheritable = 0;
	child->securebits = 0;
	child->initial_confinement.namespaced = true;
}


/*!	unshare(). Linux's check_unshare_flags() and the user namespace part
	of ksys_unshare(). Only CLONE_NEWUSER creates anything (R2); the other
	namespace kinds come with R3 and R4 and fail with EINVAL until then
	(rule 2.1), as does CLONE_SYSVSEM, which would detach from the
	semaphore undo list. The flags that only ask for what a single-threaded
	Linux process already has to itself (CLONE_THREAD, CLONE_SIGHAND,
	CLONE_VM, CLONE_FS, CLONE_FILES) are accepted from a single-threaded
	caller and change nothing. **Deviation:** Linux also accepts
	CLONE_FS and CLONE_FILES from a thread of a multi-threaded process and
	gives that thread its own copy; Haiku's teams share them, so Renguin
	refuses that with EINVAL.
*/
int64
renguin_sys_unshare(uint64 flags)
{
	const uint64 known = LX_CLONE_THREAD | LX_CLONE_FS | LX_CLONE_NEWNS
		| LX_CLONE_SIGHAND | LX_CLONE_VM | LX_CLONE_FILES | LX_CLONE_SYSVSEM
		| LX_CLONE_NEWUTS | LX_CLONE_NEWIPC | LX_CLONE_NEWNET
		| LX_CLONE_NEWUSER | LX_CLONE_NEWPID | LX_CLONE_NEWCGROUP
		| LX_CLONE_NEWTIME;
	if ((flags & ~known) != 0)
		return -LX_EINVAL;
	if ((flags & LX_CLONE_NEWUSER) != 0)
		flags |= LX_CLONE_THREAD | LX_CLONE_FS;
	if ((flags & LX_CLONE_VM) != 0)
		flags |= LX_CLONE_SIGHAND;
	if ((flags & LX_CLONE_SIGHAND) != 0)
		flags |= LX_CLONE_THREAD;
	if ((flags & (LX_CLONE_NEWNS | LX_CLONE_NEWUTS | LX_CLONE_NEWIPC
			| LX_CLONE_NEWNET | LX_CLONE_NEWPID | LX_CLONE_NEWCGROUP
			| LX_CLONE_NEWTIME | LX_CLONE_SYSVSEM)) != 0) {
		return -LX_EINVAL;
	}
	if (flags == 0)
		return 0;

	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return -LX_EINVAL;
	Thread* thread = thread_get_current_thread();
	{
		MutexLocker locker(data->lock);
		if (!renguin_team_single_threaded_locked(thread->team, data))
			return -LX_EINVAL;
	}
	if ((flags & LX_CLONE_NEWUSER) == 0)
		return 0;

	ns_creds c;
	current_creds(&c);
	renguin_userns* ns;
	status_t status = create_ns(c, &ns);
	put_creds(&c);
	if (status != 0)
		return status;
	if (chrooted(data)) {
		renguin_userns_put(ns);
		return -LX_EPERM;
	}
	status = enter_ns(data, ns);
	renguin_userns_put(ns);
	return status == B_OK ? 0 : -LX_ENOMEM;
}


// #pragma mark - handles


enum handle_kind {
	HANDLE_UID_MAP = 1,
	HANDLE_GID_MAP,
	HANDLE_SETGROUPS,
	HANDLE_NS_USER
};

struct proc_handle {
	proc_handle*	next;
	dev_t			device;
	ino_t			node;
	timespec		created;
	uint8			kind;
	bool			written;	// the file position is past 0 (map_write())
	renguin_userns*	ns;			// with a reference
	ns_creds		opener;		// with a reference to its namespace
};

static mutex sHandlesLock = MUTEX_INITIALIZER("renguin userns handles");
static proc_handle* sHandles = NULL;	// newest first
static int32 sHandleCount = 0;
static bigtime_t sLastPrune = 0;


static void
free_handle(proc_handle* handle)
{
	renguin_userns_put(handle->ns);
	put_creds(&handle->opener);
	free(handle);
}


/*!	Unlinks the handles whose file is gone: no descriptor is open on it any
	more (the unlinked file was freed with its last one), or its node now
	belongs to another file (another creation time, or linked). They go on
	\a _freed, for the caller to free without the lock. Keeps a write()
	from paying for a handle nobody can use any more: with no handle left,
	the write path checks nothing (find_handle_locked()).
*/
static void
prune_handles_locked(proc_handle** _freed)
{
	sLastPrune = system_time();
	for (proc_handle** link = &sHandles; *link != NULL;) {
		proc_handle* handle = *link;
		struct stat st;
		if (vfs_stat_node_ref(handle->device, handle->node, &st) == B_OK
			&& st.st_crtim.tv_sec == handle->created.tv_sec
			&& st.st_crtim.tv_nsec == handle->created.tv_nsec) {
			link = &handle->next;
			continue;
		}
		*link = handle->next;
		handle->next = *_freed;
		*_freed = handle;
		sHandleCount--;
	}
}


static void
free_handles(proc_handle* handle)
{
	while (handle != NULL) {
		proc_handle* next = handle->next;
		free_handle(handle);
		handle = next;
	}
}


/*!	Registers a handle for the snapshot file open as \a fd. The oldest go
	when there are too many: a write() through one of those then fails as
	for any read-only file (EBADF), a setns() with EINVAL.
*/
static status_t
add_handle(int fd, uint8 kind, renguin_userns* ns, const ns_creds& opener)
{
	struct stat st;
	status_t status = vfs_read_stat(fd, NULL, false, &st, false);
	if (status != B_OK)
		return status;
	proc_handle* handle = (proc_handle*)malloc(sizeof(proc_handle));
	if (handle == NULL)
		return B_NO_MEMORY;
	handle->device = st.st_dev;
	handle->node = st.st_ino;
	handle->created = st.st_crtim;
	handle->kind = kind;
	handle->written = false;
	handle->ns = renguin_userns_acquire(real_ns(ns));
	if (handle->ns == &sInitUserNS)
		handle->ns = NULL;
	handle->opener = opener;
	handle->opener.ns = renguin_userns_acquire(opener.ns);

	proc_handle* evicted = NULL;
	{
		MutexLocker locker(sHandlesLock);
		prune_handles_locked(&evicted);
		// a stale entry for the same node (cannot be in use)
		for (proc_handle** link = &sHandles; *link != NULL;
				link = &(*link)->next) {
			proc_handle* old = *link;
			if (old->device == handle->device && old->node == handle->node) {
				*link = old->next;
				old->next = evicted;
				evicted = old;
				sHandleCount--;
				break;
			}
		}
		handle->next = sHandles;
		sHandles = handle;
		if (++sHandleCount > kMaxHandles) {
			proc_handle** link = &sHandles;
			while ((*link)->next != NULL)
				link = &(*link)->next;
			proc_handle* oldest = *link;
			*link = NULL;
			oldest->next = evicted;
			evicted = oldest;
			sHandleCount--;
		}
	}
	free_handles(evicted);
	return B_OK;
}


/*!	The handle of \a fd, locked by sHandlesLock (which the caller then
	holds), or NULL (the lock not held): a regular file with the node and
	creation time of one.
*/
static proc_handle*
find_handle_locked(int fd, struct stat* _st)
{
	if (__atomic_load_n(&sHandleCount, __ATOMIC_RELAXED) == 0)
		return NULL;
	if (system_time() - sLastPrune > 1000000) {
		// drop the handles that are gone, at most once a second
		proc_handle* freed = NULL;
		mutex_lock(&sHandlesLock);
		prune_handles_locked(&freed);
		mutex_unlock(&sHandlesLock);
		free_handles(freed);
		if (__atomic_load_n(&sHandleCount, __ATOMIC_RELAXED) == 0)
			return NULL;
	}
	struct stat st;
	// (an unlinked file; BFS still reports one link for it, so the node
	// and its creation time tell it apart, not st_nlink)
	if (vfs_read_stat(fd, NULL, false, &st, false) != B_OK
		|| !S_ISREG(st.st_mode)) {
		return NULL;
	}
	if (_st != NULL)
		*_st = st;
	mutex_lock(&sHandlesLock);
	for (proc_handle* handle = sHandles; handle != NULL;
			handle = handle->next) {
		if (handle->device == st.st_dev && handle->node == st.st_ino
			&& handle->created.tv_sec == st.st_crtim.tv_sec
			&& handle->created.tv_nsec == st.st_crtim.tv_nsec) {
			return handle;
		}
	}
	mutex_unlock(&sHandlesLock);
	return NULL;
}


// #pragma mark - /proc files


static void
print_map(char* buffer, size_t size, renguin_userns* ns, bool gid,
	const ns_creds& reader)
{
	buffer[0] = '\0';
	ns = real_ns(ns);
	if (ns == &sInitUserNS) {
		snprintf(buffer, size, "%10u %10u %10u\n", 0u, 0u, 4294967295u);
		return;
	}
	const id_map* map = published(gid ? &ns->gid_map : &ns->uid_map);
	if (map == NULL)
		return;
	// uid_m_show(): the outer IDs as the opener's namespace sees them, or
	// the parent's when the opener is inside
	renguin_userns* lowerNS = reader.ns;
	if (lowerNS == ns)
		lowerNS = real_ns(ns->parent);
	size_t length = 0;
	for (uint32 i = 0; i < map->count && length < size; i++) {
		uint32 lower;
		if (!view(lowerNS, reader.as_user, gid, map->extents[i].lower,
				&lower)) {
			lower = (uint32)-1;
		}
		length += snprintf(buffer + length, size - length, "%10u %10u %10u\n",
			map->extents[i].first, lower, map->extents[i].count);
	}
}


int64
renguin_userns_proc_open(team_id pid, const char* name, uint64 flags)
{
	bool closeOnExec = (flags & LX_O_CLOEXEC) != 0;
	uint64 access = flags & LX_O_ACCMODE;
	uint8 kind;
	if (strcmp(name, "uid_map") == 0)
		kind = HANDLE_UID_MAP;
	else if (strcmp(name, "gid_map") == 0)
		kind = HANDLE_GID_MAP;
	else if (strcmp(name, "setgroups") == 0)
		kind = HANDLE_SETGROUPS;
	else if (strcmp(name, "ns") == 0)
		kind = HANDLE_NS_USER;
	else
		return -LX_ENOENT;
	if ((flags & LX_O_DIRECTORY) != 0)
		return -LX_ENOTDIR;

	if (kind == HANDLE_NS_USER) {
		if (access != LX_O_RDONLY)
			return -LX_EACCES;
		if (!renguin_may_read_team(pid))
			return -LX_EACCES;
	}

	ns_creds opener;
	current_creds(&opener);
	renguin_userns* ns = pid == thread_get_current_thread()->team->id
		? renguin_userns_acquire(opener.ns) : renguin_team_userns(pid);

	int64 result = 0;
	// proc_setgroups_open(): opening for writing needs CAP_SYS_ADMIN over
	// the namespace
	if (kind == HANDLE_SETGROUPS && access != LX_O_RDONLY
		&& !capable(opener, ns, LX_CAP_SYS_ADMIN)) {
		result = -LX_EPERM;
	}

	char* content = NULL;
	if (result == 0) {
		const size_t size = kMaxExtents * 34 + 1;
		content = (char*)malloc(size);
		if (content == NULL)
			result = -LX_ENOMEM;
		else if (kind == HANDLE_UID_MAP || kind == HANDLE_GID_MAP)
			print_map(content, size, ns, kind == HANDLE_GID_MAP, opener);
		else if (kind == HANDLE_SETGROUPS) {
			strlcpy(content, __atomic_load_n(&real_ns(ns)->setgroups_allowed,
				__ATOMIC_ACQUIRE) != 0 ? "allow\n" : "deny\n", size);
		} else
			content[0] = '\0';
	}

	if (result == 0) {
		result = renguin_proc_content_fd(content, strlen(content),
			closeOnExec);
		if (result >= 0 && (kind == HANDLE_NS_USER || access != LX_O_RDONLY)) {
			status_t status = add_handle((int)result, kind, ns, opener);
			if (status != B_OK) {
				_kern_close((int)result);
				result = renguin_encode(status);
			}
		}
	}
	free(content);
	renguin_userns_put(ns);
	put_creds(&opener);
	return result;
}


bool
renguin_userns_proc_stat(team_id pid, struct stat* st)
{
	renguin_userns* ns = renguin_team_userns(pid);
	memset(st, 0, sizeof(*st));
	st->st_dev = kNsfsDevice;
	st->st_ino = real_ns(ns)->inode;
	st->st_mode = S_IFREG | 0444;
	st->st_nlink = 1;
	st->st_blksize = 4096;
	renguin_userns_put(ns);
	return true;
}


int64
renguin_userns_ns_link(team_id pid, char* target, size_t size)
{
	if (!renguin_may_read_team(pid))
		return -LX_EACCES;
	renguin_userns* ns = renguin_team_userns(pid);
	snprintf(target, size, "user:[%u]", real_ns(ns)->inode);
	renguin_userns_put(ns);
	return 0;
}


bool
renguin_userns_fstat(int fd, struct stat* st)
{
	proc_handle* handle = find_handle_locked(fd, NULL);
	if (handle == NULL)
		return false;
	bool isNS = handle->kind == HANDLE_NS_USER;
	uint32 inode = real_ns(handle->ns)->inode;
	mutex_unlock(&sHandlesLock);
	if (!isNS)
		return false;
	memset(st, 0, sizeof(*st));
	st->st_dev = kNsfsDevice;
	st->st_ino = inode;
	st->st_mode = S_IFREG | 0444;
	st->st_nlink = 1;
	st->st_blksize = 4096;
	return true;
}


// #pragma mark - writing the maps


static uint64
parse_number(const char*& p)
{
	// simple_strtoul(): digits, wrapping
	uint64 value = 0;
	while (*p >= '0' && *p <= '9')
		value = value * 10 + (*p++ - '0');
	return value;
}


static inline bool
is_space(char c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f'
		|| c == '\r';
}


static const char*
skip_spaces(const char* p)
{
	while (is_space(*p))
		p++;
	return p;
}


//! mappings_overlap(): \a extent against the first \a count of \a extents
static bool
overlaps(const id_extent* extents, uint32 count, const id_extent& extent)
{
	uint32 upperFirst = extent.first;
	uint32 lowerFirst = extent.lower;
	uint32 upperLast = upperFirst + extent.count - 1;
	uint32 lowerLast = lowerFirst + extent.count - 1;
	for (uint32 i = 0; i < count; i++) {
		const id_extent& previous = extents[i];
		uint32 previousUpperLast = previous.first + previous.count - 1;
		uint32 previousLowerLast = previous.lower + previous.count - 1;
		if (previous.first <= upperLast && previousUpperLast >= upperFirst)
			return true;
		if (previous.lower <= lowerLast && previousLowerLast >= lowerFirst)
			return true;
	}
	return false;
}


//! map_write()'s parser: B_OK or B_BAD_VALUE (EINVAL)
static status_t
parse_map(char* text, id_map* map)
{
	map->count = 0;
	char* line = text;
	while (line != NULL) {
		char* next = strchr(line, '\n');
		if (next != NULL) {
			*next = '\0';
			next++;
			if (*next == '\0')
				next = NULL;
		}
		const char* p = skip_spaces(line);
		id_extent extent;
		extent.first = (uint32)parse_number(p);
		if (!is_space(*p))
			return B_BAD_VALUE;
		p = skip_spaces(p);
		extent.lower = (uint32)parse_number(p);
		if (!is_space(*p))
			return B_BAD_VALUE;
		p = skip_spaces(p);
		extent.count = (uint32)parse_number(p);
		if (*p != '\0' && !is_space(*p))
			return B_BAD_VALUE;
		p = skip_spaces(p);
		if (*p != '\0')
			return B_BAD_VALUE;
		if (extent.first == (uint32)-1 || extent.lower == (uint32)-1)
			return B_BAD_VALUE;
		if ((uint32)(extent.first + extent.count) <= extent.first)
			return B_BAD_VALUE;
		if ((uint32)(extent.lower + extent.count) <= extent.lower)
			return B_BAD_VALUE;
		if (overlaps(map->extents, map->count, extent))
			return B_BAD_VALUE;
		if (map->count + 1 == kMaxExtents && next != NULL)
			return B_BAD_VALUE;
		map->extents[map->count++] = extent;
		line = next;
	}
	return map->count == 0 ? B_BAD_VALUE : B_OK;
}


//! new_idmap_permitted() with verify_root_map(), for map \a ns's
static bool
idmap_permitted(const proc_handle& handle, renguin_userns* ns, bool gid,
	const id_map& map, const ns_creds& writer)
{
	const ns_creds& opener = handle.opener;
	renguin_userns* parent = real_ns(ns->parent);
	const int capSetID = gid ? LX_CAP_SETGID : LX_CAP_SETUID;

	if (!gid) {
		// mapping the parent's ID 0 needs CAP_SETFCAP: the creator's, when
		// it writes its own map, else the opener's over the parent
		bool zero = false;
		for (uint32 i = 0; i < map.count; i++)
			zero |= map.extents[i].lower == 0;
		if (zero) {
			bool allowed = ns == opener.ns ? ns->parent_could_setfcap
				: capable(opener, parent, LX_CAP_SETFCAP);
			if (!allowed)
				return false;
		}
	}

	// the unprivileged form: one ID, its own, the opener the owner
	if (map.count == 1 && map.extents[0].count == 1
		&& ns->owner == opener.euid) {
		uint32 host;
		if (!down(parent, opener.as_user, gid, map.extents[0].lower, 1,
				&host)) {
			host = (uint32)-1;
		}
		if (!gid && host == opener.euid)
			return true;
		if (gid && host == opener.egid
			&& __atomic_load_n(&ns->setgroups_allowed, __ATOMIC_ACQUIRE)
				== 0) {
			return true;
		}
	}

	// the privileged form: both the writer and the opener hold CAP_SETUID
	// (CAP_SETGID) over the parent
	return capable(writer, parent, capSetID)
		&& capable(opener, parent, capSetID);
}


static int64
write_map(proc_handle* handle, bool gid, char* text, size_t count)
{
	renguin_userns* ns = real_ns(handle->ns);
	// proc_uid_map_write(): not the first namespace's; the opener in it or
	// in its parent
	if (ns == &sInitUserNS)
		return -LX_EPERM;
	if (handle->opener.ns != ns && handle->opener.ns != real_ns(ns->parent))
		return -LX_EPERM;
	if (handle->written || count >= B_PAGE_SIZE)
		return -LX_EINVAL;

	ns_creds writer;
	current_creds(&writer);
	MutexLocker locker(sStateLock);
	id_map** target = gid ? &ns->gid_map : &ns->uid_map;
	int64 result = 0;
	id_map* map = NULL;
	if (*target != NULL)
		result = -LX_EPERM;		// one successful write
	else if (!capable(handle->opener, ns, LX_CAP_SYS_ADMIN))
		result = -LX_EPERM;
	else {
		map = (id_map*)malloc(sizeof(id_map));
		if (map == NULL)
			result = -LX_ENOMEM;
		else if (parse_map(text, map) != B_OK)
			result = -LX_EINVAL;
		else if (!idmap_permitted(*handle, ns, gid, *map, writer))
			result = -LX_EPERM;
		else {
			// the outer IDs, through the parent's map, to host IDs
			for (uint32 i = 0; result == 0 && i < map->count; i++) {
				uint32 host;
				if (!down(ns->parent, handle->opener.as_user, gid,
						map->extents[i].lower, map->extents[i].count,
						&host)) {
					result = -LX_EPERM;
				} else
					map->extents[i].lower = host;
			}
			// the host ranges may not overlap either (a batch 11 view
			// cannot make them, but check what is installed)
			for (uint32 i = 1; result == 0 && i < map->count; i++) {
				if (overlaps(map->extents, i, map->extents[i]))
					result = -LX_EPERM;
			}
		}
	}
	if (result == 0) {
		__atomic_store_n(target, map, __ATOMIC_RELEASE);
		map = NULL;
		result = count;
	}
	locker.Unlock();
	free(map);
	put_creds(&writer);
	return result;
}


static int64
write_setgroups(proc_handle* handle, const char* text, size_t count)
{
	if (handle->written || count >= 8)
		return -LX_EINVAL;
	const char* p = text;
	bool allow;
	if (strncmp(p, "allow", 5) == 0) {
		p += 5;
		allow = true;
	} else if (strncmp(p, "deny", 4) == 0) {
		p += 4;
		allow = false;
	} else
		return -LX_EINVAL;
	p = skip_spaces(p);
	if (*p != '\0')
		return -LX_EINVAL;

	renguin_userns* ns = real_ns(handle->ns);
	MutexLocker locker(sStateLock);
	if (allow) {
		// once denied, for good
		if (__atomic_load_n(&ns->setgroups_allowed, __ATOMIC_ACQUIRE) == 0)
			return -LX_EPERM;
	} else {
		// not after gid_map (the first namespace's counts as written)
		if (ns == &sInitUserNS || ns->gid_map != NULL)
			return -LX_EPERM;
		__atomic_store_n(&ns->setgroups_allowed, 0, __ATOMIC_RELEASE);
	}
	return count;
}


bool
renguin_userns_write(int fd, uint64 buffer, uint64 count, int64 offset,
	int64* _result)
{
	proc_handle* handle = find_handle_locked(fd, NULL);
	if (handle == NULL)
		return false;
	if (handle->kind == HANDLE_NS_USER) {
		mutex_unlock(&sHandlesLock);
		return false;
	}
	// The handle may be evicted once the lock is dropped: work on a copy
	// with references of its own.
	proc_handle copy = *handle;
	renguin_userns_acquire(copy.ns);
	renguin_userns_acquire(copy.opener.ns);
	mutex_unlock(&sHandlesLock);

	int64 result;
	if (offset >= 0) {
		// pwrite(): the files are not seekable (seq_file), and Linux's
		// ksys_pwrite64() refuses a file without FMODE_PWRITE
		result = -LX_ESPIPE;
	} else if (count >= B_PAGE_SIZE) {
		// too much for either: the checks before the copy, in their order
		result = copy.kind == HANDLE_SETGROUPS ? -LX_EINVAL
			: write_map(&copy, copy.kind == HANDLE_GID_MAP, NULL, count);
	} else {
		char* text = (char*)malloc(count + 1);
		if (text == NULL)
			result = -LX_ENOMEM;
		else if (renguin_copy_in(text, buffer, count) != B_OK)
			result = -LX_EFAULT;
		else {
			text[count] = '\0';
			if (copy.kind == HANDLE_SETGROUPS)
				result = write_setgroups(&copy, text, count);
			else {
				result = write_map(&copy, copy.kind == HANDLE_GID_MAP, text,
					count);
			}
		}
		free(text);
	}

	if (result > 0) {
		// the file position is past 0 now: a second write() of the same
		// open file fails with EINVAL (map_write(), proc_setgroups_write())
		MutexLocker locker(sHandlesLock);
		for (proc_handle* h = sHandles; h != NULL; h = h->next) {
			if (h->device == copy.device && h->node == copy.node)
				h->written = true;
		}
	}
	renguin_userns_put(copy.ns);
	renguin_userns_put(copy.opener.ns);
	*_result = result;
	return true;
}


// #pragma mark - setns


/*!	setns() into a user namespace (userns_install()). The other kinds come
	with R3 and R4: their descriptors do not exist yet, so any descriptor
	that is not a user namespace's is EINVAL, as Linux says for a
	descriptor that is no namespace.
*/
int64
renguin_sys_setns(int fd, int type)
{
	struct stat st;
	if (vfs_read_stat(fd, NULL, false, &st, false) != B_OK)
		return -LX_EBADF;
	proc_handle* handle = find_handle_locked(fd, NULL);
	if (handle == NULL)
		return -LX_EINVAL;
	if (handle->kind != HANDLE_NS_USER) {
		mutex_unlock(&sHandlesLock);
		return -LX_EINVAL;
	}
	renguin_userns* target = renguin_userns_acquire(real_ns(handle->ns));
	mutex_unlock(&sHandlesLock);

	int64 result = 0;
	renguin_team* data = renguin_current_team();
	Thread* thread = thread_get_current_thread();
	if (type != 0 && type != LX_CLONE_NEWUSER)
		result = -LX_EINVAL;
	else if (data == NULL)
		result = -LX_EINVAL;
	else if (target == real_ns(data->userns))
		result = -LX_EINVAL;	// no capabilities by re-entering
	else {
		MutexLocker locker(data->lock);
		if (!renguin_team_single_threaded_locked(thread->team, data))
			result = -LX_EINVAL;
	}
	if (result == 0 && !renguin_userns_capable(LX_CAP_SYS_ADMIN, target))
		result = -LX_EPERM;
	if (result == 0 && enter_ns(data, target) != B_OK)
		result = -LX_ENOMEM;
	renguin_userns_put(target);
	return result;
}


// #pragma mark - exec


/*!	renguin_load() of a program execve() started (\a creds valid): the
	set-uid and set-gid bits of the image the kernel opened (\a fd), and the
	capabilities, as Linux's bprm_fill_uid() and cap_bprm_creds_from_file()
	decide them.

	Haiku's exec has already applied the bits by path
	(update_set_id_user_and_group()). For a Renguin execve the decision is
	made again on the open file and replaces Haiku's: a bit is ignored under
	no_new_privs, and when the file's owner or group is unmapped in the
	team's namespace; otherwise it is honoured. The saved IDs become the
	effective ones, as on Linux. A file opened by descriptor is the one the
	loader maps, so a rename in between changes nothing.

	The capabilities: in a namespace other than the first, a team whose
	real or effective uid is 0 there (unless SECBIT_NOROOT) gets the
	bounding and inheritable sets as its permitted set, effective when the
	effective uid is 0; any other gets none (no file capabilities, no
	ambient set). Under no_new_privs nothing is gained over what was
	permitted before. In the first namespace the effective uid gives the
	set as before (process.cpp), less what the bounding set, SECBIT_NOROOT
	and no_new_privs keep out.
*/
void
renguin_exec_apply_creds(Team* team, renguin_team* data,
	const renguin_exec_creds* creds, int fd)
{
	data->cap_bounding = RENGUIN_ALL_CAPABILITIES;
	data->cap_inheritable = 0;
	data->securebits = 0;
	data->ns_permitted = data->ns_effective = 0;
	data->capabilities_dropped = 0;
	data->effective_dropped = 0;
	if (!creds->valid) {
		// No record of what execve() saw: a thread that was confined only
		// after it (another thread's TSYNC, path.cpp's
		// renguin_exec_refresh()). Its set-uid bits are refused: the
		// effective IDs become the real ones (fail closed).
		if (renguin_confined(data->initial_confinement)) {
			TeamLocker teamLocker(team);
			team->effective_uid = team->saved_set_uid = team->real_uid;
			team->effective_gid = team->saved_set_gid = team->real_gid;
		}
		return;
	}
	data->cap_bounding = creds->bounding;
	data->cap_inheritable = creds->inheritable;
	data->securebits = creds->securebits & ~LX_SECBIT_KEEP_CAPS;

	const bool noNewPrivs = data->initial_confinement.no_new_privs;
	struct stat st;
	bool haveStat = vfs_read_stat(fd, NULL, false, &st, false) == B_OK;
	bool ignore = noNewPrivs || !haveStat;
	if (!ignore && data->userns != NULL) {
		uint32 id;
		ignore = !view(data->userns, false, false, st.st_uid, &id)
			|| !view(data->userns, false, true, st.st_gid, &id);
	}
	uint32 euid = creds->effective_uid;
	uint32 egid = creds->effective_gid;
	if (!ignore && (st.st_mode & S_ISUID) != 0)
		euid = st.st_uid;
	if (!ignore && (st.st_mode & (S_ISGID | S_IXGRP)) == (S_ISGID | S_IXGRP))
		egid = st.st_gid;
	uint32 ruid, rgid;
	{
		TeamLocker teamLocker(team);
		team->effective_uid = team->saved_set_uid = euid;
		team->effective_gid = team->saved_set_gid = egid;
		ruid = team->real_uid;
		rgid = team->real_gid;
	}

	const bool noRoot = (data->securebits & LX_SECBIT_NOROOT) != 0;
	const uint64 fromRoot = data->cap_bounding | data->cap_inheritable;
	if (data->userns != NULL) {
		uint32 realID = renguin_uid_view(data, ruid);
		uint32 effectiveID = renguin_uid_view(data, euid);
		uint64 permitted = 0;
		if (!noRoot && (realID == 0 || effectiveID == 0))
			permitted = fromRoot;
		if (noNewPrivs && (permitted & ~creds->permitted) != 0) {
			// downgrade: no more than they had; and the IDs it would have
			// gained with them are the real ones
			permitted &= creds->permitted;
			TeamLocker teamLocker(team);
			team->effective_uid = team->saved_set_uid = ruid;
			team->effective_gid = team->saved_set_gid = rgid;
			effectiveID = realID;
		}
		data->ns_permitted = permitted;
		data->ns_effective = !noRoot && effectiveID == 0 ? permitted : 0;
		return;
	}

	uint64 dropped = RENGUIN_ALL_CAPABILITIES & ~fromRoot;
	if (noRoot)
		dropped = RENGUIN_ALL_CAPABILITIES;
	if (noNewPrivs)
		dropped |= RENGUIN_ALL_CAPABILITIES & ~creds->permitted;
	data->capabilities_dropped = dropped;
	data->effective_dropped = dropped;
}


// #pragma mark - /proc access


/*!	Until R7 brings Linux's ptrace_may_access(), /proc/<pid>/ns/user of
	another team is allowed as its PTRACE_MODE_READ_FSCREDS check allows it
	to the same user: the caller's effective IDs (fsuid and fsgid follow
	them on Haiku) are the target's real, effective and saved ones, or the
	caller holds CAP_SYS_PTRACE over the target's namespace. A native team
	never matches (section 5.1). Dumpability (PR_SET_DUMPABLE) is not kept
	yet, so every Linux team counts as dumpable.
*/
bool
renguin_may_read_team(team_id pid)
{
	Thread* thread = thread_get_current_thread();
	if (pid == thread->team->id)
		return true;
	Team* target = Team::Get(pid);
	if (target == NULL)
		return false;
	BReference<Team> targetReference(target, true);
	if (!renguin_is_linux_team(target))
		return false;
	uint32 uid, gid;
	{
		TeamLocker teamLocker(thread->team);
		uid = thread->team->effective_uid;
		gid = thread->team->effective_gid;
	}
	bool same;
	{
		TeamLocker teamLocker(target);
		same = target->real_uid == uid && target->effective_uid == uid
			&& target->saved_set_uid == uid && target->real_gid == gid
			&& target->effective_gid == gid && target->saved_set_gid == gid;
	}
	if (same)
		return true;
	renguin_userns* ns = renguin_team_userns(pid);
	bool result = renguin_userns_capable(LX_CAP_SYS_PTRACE, ns);
	renguin_userns_put(ns);
	return result;
}
