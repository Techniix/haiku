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
 * are open /proc files like the rest of Renguin's (procfs.cpp's
 * open_content(): a snapshot in an open file description of Renguin's
 * own, with no name). Each carries a handle (below) with what Linux keeps
 * with the open file: the namespace and the opener's credentials
 * (f_cred). Every write path of the kernel reaches the descriptor's write
 * hook, which hands map and setgroups writes to this file; an ns/user
 * descriptor is read-only (EBADF).
 */


#include "renguin.h"
#include "linux_defs.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <KernelExport.h>

#include <fcntl.h>
#include <sys/stat.h>

#include <fs/fd.h>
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

#define LX_CAP_SETGID			6
#define LX_CAP_SETUID			7
#define LX_CAP_SYS_PTRACE		19
#define LX_CAP_SYS_CHROOT		18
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
	renguin_userns*	live_next;	// sLiveList, under sCountLock
	renguin_userns*	live_previous;
	int32			max_namespaces;	// R5: user.max_user_namespaces in it
	int32			descendants;	// R5: live namespaces below it
		// (both under sCountLock): Linux's ucounts of UCOUNT_USER_NAMESPACES,
		// checked at every level up when a namespace is made
};

// The first namespace: its maps are the identity ("0 0 4294967295"), seen
// through the reader's batch 11 view.
static renguin_userns sInitUserNS = {
	1, NULL, 0, 0, 0, kInitInode, true, 1, NULL, NULL, NULL, NULL,
	16384, 0		// kMaxUserNamespaces, below
};

// Linux's userns_state_mutex: map writes and setgroups.
static mutex sStateLock = MUTEX_INITIALIZER("renguin userns state");

/*!	R2 review: how many user namespaces may exist, and their inode numbers.
	Linux's max_user_namespaces (/proc/sys/user/max_user_namespaces) counts
	the namespaces each user created, at every level (inc_user_namespaces()),
	against a limit that defaults to half of max_threads; one more fails
	with ENOSPC. Every Renga team runs as host user 0, so a per-user count
	would be one pool anyway: Renguin counts all namespaces together against
	kMaxUserNamespaces, of Linux's order of magnitude. A namespace costs
	about 150 bytes plus its maps, which are kept at their written size
	(write_map()); the limit bounds the total (about 130 MiB in the worst
	case of every namespace holding two maps of 340 lines, which only a
	privileged writer can make; a few MiB for ordinary one-line maps).
	Inode numbers come from PROC_DYNAMIC_FIRST up and, after a wrap, skip
	the ones in use, so a live namespace's number is never given to
	another (Linux's ns_alloc_inum() takes a free one from an IDA).
*/
static const int32 kMaxUserNamespaces = 16384;

static mutex sCountLock = MUTEX_INITIALIZER("renguin userns count");
static int32 sNamespaceCount = 0;
static renguin_userns* sLiveList = NULL;
static uint32 sNextInode = kFirstInode;
static bool sInodesWrapped = false;


static bool
inode_in_use_locked(uint32 inode)
{
	for (renguin_userns* ns = sLiveList; ns != NULL; ns = ns->live_next) {
		if (ns->inode == inode)
			return true;
	}
	return false;
}


/*!	Counts \a ns, made in \a parent, against the limit and gives it an
	inode number: B_OK, or ENOSPC. R5: also against each enclosing
	namespace's own max_user_namespaces (Linux's inc_ucount() walks up the
	chain), which bubblewrap's --disable-userns sets to 1.
*/
static status_t
account_ns(renguin_userns* ns, renguin_userns* parent)
{
	MutexLocker locker(sCountLock);
	if (sNamespaceCount >= kMaxUserNamespaces)
		return ENOSPC;
	for (renguin_userns* level = parent; level != NULL;
			level = level->parent != NULL ? level->parent
				: (level == &sInitUserNS ? NULL : &sInitUserNS)) {
		if (level->descendants + 1 > level->max_namespaces)
			return ENOSPC;
	}
	for (renguin_userns* level = parent; level != NULL;
			level = level->parent != NULL ? level->parent
				: (level == &sInitUserNS ? NULL : &sInitUserNS)) {
		level->descendants++;
	}
	ns->max_namespaces = kMaxUserNamespaces;
	sNamespaceCount++;

	uint32 inode;
	do {
		inode = sNextInode;
		if (sNextInode == 0xffffffff) {
			sNextInode = kFirstInode;
			sInodesWrapped = true;
		} else
			sNextInode++;
	} while (sInodesWrapped && inode_in_use_locked(inode));
	ns->inode = inode;

	ns->live_previous = NULL;
	ns->live_next = sLiveList;
	if (sLiveList != NULL)
		sLiveList->live_previous = ns;
	sLiveList = ns;
	return B_OK;
}


static void
unaccount_ns(renguin_userns* ns, renguin_userns* parent)
{
	MutexLocker locker(sCountLock);
	sNamespaceCount--;
	for (renguin_userns* level = parent; level != NULL;
			level = level->parent != NULL ? level->parent
				: (level == &sInitUserNS ? NULL : &sInitUserNS)) {
		level->descendants--;
	}
	if (ns->live_previous != NULL)
		ns->live_previous->live_next = ns->live_next;
	else
		sLiveList = ns->live_next;
	if (ns->live_next != NULL)
		ns->live_next->live_previous = ns->live_previous;
}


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


/*!	The user namespace \a ns was made in; NULL for one made in the first
	(and for the first). \a ns keeps it alive.
*/
renguin_userns*
renguin_userns_parent(const renguin_userns* ns)
{
	if (ns == NULL || ns == &sInitUserNS || ns->parent == &sInitUserNS)
		return NULL;
	return ns->parent;
}


void
renguin_userns_put(renguin_userns* ns)
{
	while (ns != NULL && ns != &sInitUserNS) {
		if (atomic_add(&ns->refs, -1) != 1)
			return;
		renguin_userns* parent = ns->parent;
		unaccount_ns(ns, parent != NULL ? parent : &sInitUserNS);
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


/*!	fix/udev-chromium-root: the kernel's credentials (a uevent's or a
	netlink reply's SCM_CREDENTIALS: GLOBAL_ROOT_UID and _GID on Linux) as
	\a data sees them. In the first namespace that is 0 also for a
	normal-user team, which sees Renga's user (host 0) as 1000: the kernel
	is not that user, and libudev (eudev's, systemd's) drops a uevent from
	any other uid. In another namespace, Linux's from_kuid_munged(): the
	ID the map gives Linux's root, or the overflow ID. A namespace that a
	normal-user team made maps that user (host 0 seen as 1000), not root;
	there the kernel is unmapped, as for a Linux container (no uevents).
*/
uint32
renguin_kernel_id_view(const renguin_team* data, bool gid)
{
	if (data == NULL || data->userns == NULL
		|| real_ns(data->userns) == &sInitUserNS) {
		return 0;
	}
	if (data->as_user)
		return kOverflowID;
	uint32 id;
	return view(data->userns, false, gid, 0, &id) ? id : kOverflowID;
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
	renguin_userns* ns = (renguin_userns*)calloc(1, sizeof(renguin_userns));
	if (ns == NULL)
		return -LX_ENOMEM;
	ns->owner = c.euid;
	ns->group = c.egid;
	// inc_user_namespaces(): ENOSPC over the limit
	if (account_ns(ns, c.ns) != B_OK) {
		free(ns);
		return -LX_ENOSPC;
	}
	// The creator's IDs must be mapped in the parent (the first maps all).
	uint32 id;
	if (!view(c.ns, c.as_user, false, c.euid, &id)
		|| !view(c.ns, c.as_user, true, c.egid, &id)) {
		unaccount_ns(ns, c.ns);
		free(ns);
		return -LX_EPERM;
	}
	ns->refs = 1;
	ns->parent = c.ns == &sInitUserNS ? NULL : renguin_userns_acquire(c.ns);
	ns->level = c.ns->level + 1;
	ns->parent_could_setfcap = (c.effective & (1ULL << LX_CAP_SETFCAP)) != 0;
	ns->setgroups_allowed
		= __atomic_load_n(&c.ns->setgroups_allowed, __ATOMIC_ACQUIRE);
	*_ns = ns;
	return 0;
}


/*!	Linux's current_chrooted(): a chroot() root in the first table, or (R3b)
	a root position other than the namespace's root inside a namespace.
*/
static bool
chrooted(renguin_team* data)
{
	if (renguin_ns_active() && renguin_ns_chrooted())
		return true;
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
	if ((flags & LX_CLONE_NEWNS) != 0)
		flags |= LX_CLONE_FS;
	// R4 PR B: the UTS, IPC, network and cgroup kinds are implemented;
	// CLONE_NEWTIME and an explicit CLONE_SYSVSEM stay EINVAL (rule 2.1).
	// CLONE_NEWIPC implies CLONE_SYSVSEM on Linux (the old namespace's
	// semaphores become unreachable); Renguin keeps no undo list per
	// process, so the implied detach changes nothing.
	if ((flags & (LX_CLONE_NEWTIME | LX_CLONE_SYSVSEM)) != 0)
		return -LX_EINVAL;
	if (flags == 0)
		return 0;
	const uint64 kSimpleKinds = LX_CLONE_NEWUTS | LX_CLONE_NEWIPC
		| LX_CLONE_NEWNET | LX_CLONE_NEWCGROUP;

	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return -LX_EINVAL;
	Thread* thread = thread_get_current_thread();
	// R4: CLONE_NEWPID implies nothing (Linux's check_unshare_flags()), so
	// a thread of a multi-threaded team may use it alone. R4 PR B: the UTS,
	// IPC, network and cgroup kinds need a single-threaded team
	// (**deviation**: Linux changes the calling thread's only; Renguin's
	// are the team's, which its other threads read without a lock, as the
	// review of PR A found for pid_for_children)
	if ((flags & (LX_CLONE_THREAD | LX_CLONE_SIGHAND | LX_CLONE_VM
			| LX_CLONE_FS | LX_CLONE_FILES | kSimpleKinds)) != 0) {
		MutexLocker locker(data->lock);
		if (!renguin_team_single_threaded_locked(thread->team, data))
			return -LX_EINVAL;
	}
	// R6 (review of PR #109, finding 2): CLONE_FS, asked for or implied by
	// CLONE_NEWUSER or CLONE_NEWNS, gives the caller file system
	// information of its own: it leaves a clone(CLONE_FS) share, as Linux's
	// unshare_fs() (the CVE-2013-1858 class: a partner with all
	// capabilities in a user namespace of its own must not move this
	// team's root or working directory). Single-threaded here.
	if ((flags & LX_CLONE_FS) != 0)
		renguin_fs_share_leave(data);
	if ((flags & (LX_CLONE_NEWUSER | LX_CLONE_NEWNS | LX_CLONE_NEWPID
			| kSimpleKinds)) == 0) {
		return 0;
	}
	// R4: a second CLONE_NEWPID before the first namespace's pid 1 exists
	// is EINVAL (copy_pid_ns()), checked first so that a refused call
	// changes nothing
	if ((flags & LX_CLONE_NEWPID) != 0 && !renguin_pidns_children_own())
		return -LX_EINVAL;

	// R3a: CLONE_NEWNS needs CAP_SYS_ADMIN in the caller's user namespace;
	// with CLONE_NEWUSER that is the new one, whose creator has it (Linux's
	// unshare_userns() comes first, unshare_nsproxy_namespaces() checks
	// with the new credentials). Without it, the check comes first, so a
	// refused call changes nothing. R4: the same for CLONE_NEWPID.
	// Review fix round 2 (PR B finding 7): the UTS, IPC, network and cgroup
	// namespaces are made first, owned by the user namespace they will be
	// in (the new one with CLONE_NEWUSER), so that a refusal (ENOSPC, EPERM)
	// changes nothing; they are installed last.
	renguin_simplens* fresh[RENGUIN_SIMPLE_NS_KINDS] = {};
	struct FreshPutter {
		renguin_simplens** ns;
		~FreshPutter() { renguin_simplens_put_all(ns); }
	} freshPutter = { fresh };

	if ((flags & LX_CLONE_NEWUSER) == 0) {
		if (!renguin_userns_capable(LX_CAP_SYS_ADMIN, data->userns))
			return -LX_EPERM;
		int64 result = renguin_simplens_create_for_clone(
			flags & kSimpleKinds, data->userns, fresh);
		if (result != 0)
			return result;
		if ((flags & LX_CLONE_NEWNS) != 0) {
			result = renguin_mntns_unshare(false);
			if (result != 0)
				return result;
		}
		if ((flags & LX_CLONE_NEWPID) != 0) {
			result = renguin_pidns_unshare();
			if (result != 0)
				return result;
		}
		return renguin_simplens_install(fresh);
	}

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
	{
		int64 result = renguin_simplens_create_for_clone(
			flags & kSimpleKinds, ns, fresh);
		if (result != 0) {
			renguin_userns_put(ns);
			return result;
		}
	}
	status = enter_ns(data, ns);
	renguin_userns_put(ns);
	if (status != B_OK)
		return -LX_ENOMEM;
	if ((flags & LX_CLONE_NEWNS) != 0) {
		int64 result = renguin_mntns_unshare(true);
		if (result != 0)
			return result;
	}
	if ((flags & LX_CLONE_NEWPID) != 0) {
		int64 result = renguin_pidns_unshare();
		if (result != 0)
			return result;
	}
	return renguin_simplens_install(fresh);
}


// #pragma mark - handles


enum handle_kind {
	HANDLE_UID_MAP = 1,
	HANDLE_GID_MAP,
	HANDLE_SETGROUPS,
	HANDLE_NS_USER,
	HANDLE_NS_MNT,		// R3a: /proc/<pid>/ns/mnt
	HANDLE_NS_PID,		// R4: /proc/<pid>/ns/pid and pid_for_children
	HANDLE_NS_SIMPLE,	// R4 PR B: ns/uts, ns/ipc, ns/net, ns/cgroup
	HANDLE_MAX_USERNS	// R5: /proc/sys/user/max_user_namespaces
};

/*!	What Linux keeps with an open map, setgroups or ns/user file: the
	namespace and the opener's credentials (f_cred). Owned by the open file
	description (procfs.cpp's open_content()): it is made before the
	descriptor is installed in the opener's table and freed with the
	descriptor, so dup(), fork(), exec and SCM_RIGHTS carry it, and nothing
	about descriptor numbers or file nodes can point at another one. Whether
	the file was written (map_write()'s position check) is the open file's
	position.
*/
struct renguin_userns_handle {
	uint8			kind;
	renguin_userns*	ns;			// with a reference (NULL: the first)
	ns_creds		opener;		// with a reference to its namespace
	renguin_mntns*	mntns;		// R3a: HANDLE_NS_MNT's, with a reference
								// (NULL: the first table)
	renguin_pidns*	pidns;		// R4: HANDLE_NS_PID's, with a reference
								// (NULL: the first namespace)
	renguin_simplens* simplens;	// R4 PR B: HANDLE_NS_SIMPLE's, with a
	int32			simple_kind;	// reference (NULL: the first), and kind
};

typedef renguin_userns_handle proc_handle;

static int64 write_max_namespaces(proc_handle* handle, const char* text);


static proc_handle*
new_handle(uint8 kind, renguin_userns* ns, const ns_creds& opener)
{
	proc_handle* handle = (proc_handle*)malloc(sizeof(proc_handle));
	if (handle == NULL)
		return NULL;
	handle->kind = kind;
	handle->ns = renguin_userns_acquire(real_ns(ns));
	if (handle->ns == &sInitUserNS)
		handle->ns = NULL;
	handle->opener = opener;
	handle->opener.ns = renguin_userns_acquire(opener.ns);
	handle->mntns = NULL;
	handle->pidns = NULL;
	handle->simplens = NULL;
	handle->simple_kind = -1;
	return handle;
}


void
renguin_userns_handle_free(proc_handle* handle)
{
	renguin_userns_put(handle->ns);
	put_creds(&handle->opener);
	renguin_mntns_put(handle->mntns);
	renguin_pidns_put(handle->pidns);
	renguin_simplens_put(handle->simplens);
	free(handle);
}


// #pragma mark - /proc files


//! What stat() of an nsfs file of \a ns says.
static void
ns_stat(renguin_userns* ns, struct stat* st)
{
	memset(st, 0, sizeof(*st));
	st->st_dev = kNsfsDevice;
	st->st_ino = real_ns(ns)->inode;
	st->st_mode = S_IFREG | 0444;
	st->st_nlink = 1;
	st->st_blksize = 4096;
}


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
renguin_userns_proc_open(team_id pid, const char* name, uint64 flags,
	const struct stat* fileStat, const char* procPath)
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
	else if (strcmp(name, "ns/mnt") == 0)
		kind = HANDLE_NS_MNT;
	else if (strcmp(name, "ns/pid") == 0
		|| strcmp(name, "ns/pid_for_children") == 0)
		kind = HANDLE_NS_PID;
	else if (strncmp(name, "ns/", 3) == 0
		&& renguin_simplens_kind(name + 3) >= 0)
		kind = HANDLE_NS_SIMPLE;
	else
		return -LX_ENOENT;
	if ((flags & LX_O_DIRECTORY) != 0)
		return -LX_ENOTDIR;

	if (kind == HANDLE_NS_MNT) {
		// R3a: an nsfs file of the team's mount namespace, for setns()
		if (access != LX_O_RDONLY)
			return -LX_EACCES;
		if (!renguin_may_read_team(pid))
			return -LX_EACCES;
		ns_creds opener;
		current_creds(&opener);
		proc_handle* handle = new_handle(kind, NULL, opener);
		put_creds(&opener);
		if (handle == NULL)
			return -LX_ENOMEM;
		handle->mntns = renguin_mntns_acquire_of(pid);
		struct stat st;
		memset(&st, 0, sizeof(st));
		st.st_dev = kNsfsDevice;
		st.st_ino = renguin_mntns_inode(handle->mntns);
		st.st_mode = S_IFREG | 0444;
		st.st_nlink = 1;
		st.st_blksize = 4096;
		char link[48];
		snprintf(link, sizeof(link), "mnt:[%u]",
			renguin_mntns_inode(handle->mntns));
		int64 result = renguin_proc_content_fd("", 0, LX_O_RDONLY,
			closeOnExec, &st, link, NULL, handle);
		if (result < 0)
			renguin_userns_handle_free(handle);
		return result;
	}

	if (kind == HANDLE_NS_SIMPLE) {
		// R4 PR B: an nsfs file of the team's UTS, IPC, network or cgroup
		// namespace, for setns()
		if (access != LX_O_RDONLY)
			return -LX_EACCES;
		if (!renguin_may_read_team(pid))
			return -LX_EACCES;
		int32 simpleKind = renguin_simplens_kind(name + 3);
		ns_creds opener;
		current_creds(&opener);
		proc_handle* handle = new_handle(kind, NULL, opener);
		put_creds(&opener);
		if (handle == NULL)
			return -LX_ENOMEM;
		handle->simple_kind = simpleKind;
		handle->simplens = renguin_simplens_acquire_of(pid, simpleKind);
		uint32 inode = renguin_simplens_inode(simpleKind, handle->simplens);
		struct stat st;
		ns_stat(NULL, &st);
		st.st_ino = inode;
		char link[48];
		snprintf(link, sizeof(link), "%s:[%u]",
			renguin_simplens_kind_name(simpleKind), inode);
		int64 result = renguin_proc_content_fd("", 0, LX_O_RDONLY,
			closeOnExec, &st, link, NULL, handle);
		if (result < 0)
			renguin_userns_handle_free(handle);
		return result;
	}

	if (kind == HANDLE_NS_PID) {
		// R4: an nsfs file of the team's PID namespace, or the one its
		// children are made in, for setns()
		if (access != LX_O_RDONLY)
			return -LX_EACCES;
		if (!renguin_may_read_team(pid))
			return -LX_EACCES;
		bool forChildren = strcmp(name, "ns/pid_for_children") == 0;
		ns_creds opener;
		current_creds(&opener);
		proc_handle* handle = new_handle(kind, NULL, opener);
		put_creds(&opener);
		if (handle == NULL)
			return -LX_ENOMEM;
		bool missing;
		handle->pidns = renguin_pidns_acquire_of(pid, forChildren, &missing);
		if (missing) {
			renguin_userns_handle_free(handle);
			return -LX_ENOENT;
		}
		struct stat st;
		ns_stat(NULL, &st);
		st.st_ino = renguin_pidns_inode(handle->pidns);
		char link[48];
		snprintf(link, sizeof(link), "pid:[%u]",
			renguin_pidns_inode(handle->pidns));
		int64 result = renguin_proc_content_fd("", 0, LX_O_RDONLY,
			closeOnExec, &st, link, NULL, handle);
		if (result < 0)
			renguin_userns_handle_free(handle);
		return result;
	}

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

	// The handle goes with the descriptor from the start
	// (renguin_proc_content_fd() installs it complete).
	proc_handle* handle = NULL;
	if (result == 0 && (kind == HANDLE_NS_USER || access != LX_O_RDONLY)) {
		handle = new_handle(kind, ns, opener);
		if (handle == NULL)
			result = -LX_ENOMEM;
	}
	if (result == 0) {
		struct stat st;
		char link[48];
		if (kind == HANDLE_NS_USER) {
			// what fstat() and readlink() of an nsfs file say
			ns_stat(ns, &st);
			snprintf(link, sizeof(link), "user:[%u]", real_ns(ns)->inode);
			fileStat = &st;
			procPath = link;
		}
		result = renguin_proc_content_fd(content, strlen(content),
			kind == HANDLE_NS_USER ? (uint64)LX_O_RDONLY : access,
			closeOnExec, fileStat, procPath,
			kind == HANDLE_NS_USER ? NULL : procPath, handle);
		if (result < 0 && handle != NULL)
			renguin_userns_handle_free(handle);
	}
	free(content);
	renguin_userns_put(ns);
	put_creds(&opener);
	return result;
}


bool
renguin_userns_proc_stat(team_id pid, const char* kind, struct stat* st)
{
	int32 simpleKind = renguin_simplens_kind(kind);
	if (simpleKind >= 0) {
		renguin_simplens* ns = renguin_simplens_acquire_of(pid, simpleKind);
		ns_stat(NULL, st);
		st->st_ino = renguin_simplens_inode(simpleKind, ns);
		renguin_simplens_put(ns);
		return true;
	}
	if (strcmp(kind, "pid") == 0 || strcmp(kind, "pid_for_children") == 0) {
		bool missing;
		renguin_pidns* pidns = renguin_pidns_acquire_of(pid,
			strcmp(kind, "pid_for_children") == 0, &missing);
		if (missing)
			return false;
		ns_stat(NULL, st);
		st->st_ino = renguin_pidns_inode(pidns);
		renguin_pidns_put(pidns);
		return true;
	}
	if (strcmp(kind, "mnt") == 0) {
		renguin_mntns* mntns = renguin_mntns_acquire_of(pid);
		ns_stat(NULL, st);
		st->st_ino = renguin_mntns_inode(mntns);
		renguin_mntns_put(mntns);
		return true;
	}
	renguin_userns* ns = renguin_team_userns(pid);
	ns_stat(ns, st);
	renguin_userns_put(ns);
	return true;
}


int64
renguin_userns_ns_link(team_id pid, const char* kind, char* target,
	size_t size)
{
	if (!renguin_may_read_team(pid))
		return -LX_EACCES;
	int32 simpleKind = renguin_simplens_kind(kind);
	if (simpleKind >= 0) {
		renguin_simplens* ns = renguin_simplens_acquire_of(pid, simpleKind);
		snprintf(target, size, "%s:[%u]", kind,
			renguin_simplens_inode(simpleKind, ns));
		renguin_simplens_put(ns);
		return 0;
	}
	if (strcmp(kind, "pid") == 0 || strcmp(kind, "pid_for_children") == 0) {
		// Linux shows both as "pid:[inode]"
		bool missing;
		renguin_pidns* pidns = renguin_pidns_acquire_of(pid,
			strcmp(kind, "pid_for_children") == 0, &missing);
		if (missing)
			return -LX_ENOENT;
		snprintf(target, size, "pid:[%u]", renguin_pidns_inode(pidns));
		renguin_pidns_put(pidns);
		return 0;
	}
	if (strcmp(kind, "mnt") == 0) {
		renguin_mntns* mntns = renguin_mntns_acquire_of(pid);
		snprintf(target, size, "mnt:[%u]", renguin_mntns_inode(mntns));
		renguin_mntns_put(mntns);
		return 0;
	}
	renguin_userns* ns = renguin_team_userns(pid);
	snprintf(target, size, "user:[%u]", real_ns(ns)->inode);
	renguin_userns_put(ns);
	return 0;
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
		// mapping the parent's ID 0 needs CAP_SETFCAP (verify_root_map()):
		// when the opener is inside the namespace (its creator, a child of
		// it, or a team that joined with setns()), the creator's at the
		// time it made the namespace; when the opener is in the parent,
		// the opener's over the parent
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
write_map(proc_handle* handle, bool gid, char* text, size_t count,
	off_t position)
{
	renguin_userns* ns = real_ns(handle->ns);
	// proc_uid_map_write(): not the first namespace's; the opener in it or
	// in its parent
	if (ns == &sInitUserNS)
		return -LX_EPERM;
	if (handle->opener.ns != ns && handle->opener.ns != real_ns(ns->parent))
		return -LX_EPERM;
	if (position != 0 || count >= B_PAGE_SIZE)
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
		// kept at its written size: a one-line map costs 16 bytes, not
		// the 4 KiB of 340 lines
		id_map* shrunk = (id_map*)realloc(map,
			offsetof(id_map, extents) + map->count * sizeof(id_extent));
		if (shrunk != NULL)
			map = shrunk;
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
write_setgroups(proc_handle* handle, const char* text, size_t count,
	off_t position)
{
	if (position != 0 || count >= 8)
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


/*!	write() of an open map or setgroups file at its \a position (procfs.cpp's
	write hook, which has refused pwrite() with ESPIPE already: Linux's
	ksys_pwrite64() refuses a seq_file, which has no FMODE_PWRITE). A
	native team holding such a descriptor (passed to it, or kept across a
	native exec) is refused: it has no credentials in Linux's sense.
*/
int64
renguin_userns_handle_write(proc_handle* handle, uint64 buffer, size_t count,
	off_t position)
{
	if (handle->kind == HANDLE_NS_USER)
		return -LX_EBADF;
	if (renguin_current_team() == NULL)
		return -LX_EPERM;

	int64 result;
	if (count >= B_PAGE_SIZE) {
		// too much for either: the checks before the copy, in their order
		result = handle->kind == HANDLE_SETGROUPS ? -LX_EINVAL
			: write_map(handle, handle->kind == HANDLE_GID_MAP, NULL, count,
				position);
	} else {
		char* text = (char*)malloc(count + 1);
		if (text == NULL)
			result = -LX_ENOMEM;
		else if (renguin_copy_in(text, buffer, count) != B_OK)
			result = -LX_EFAULT;
		else {
			text[count] = '\0';
			if (handle->kind == HANDLE_SETGROUPS)
				result = write_setgroups(handle, text, count, position);
			else if (handle->kind == HANDLE_MAX_USERNS) {
				result = write_max_namespaces(handle, text);
				if (result == 0)
					result = count;
			} else {
				result = write_map(handle, handle->kind == HANDLE_GID_MAP,
					text, count, position);
			}
		}
		free(text);
	}
	return result;
}


// #pragma mark - R5: user.max_user_namespaces


//! The calling team's user namespace's max_user_namespaces
int32
renguin_userns_max_namespaces()
{
	ns_creds c;
	current_creds(&c);
	MutexLocker locker(sCountLock);
	int32 value = c.ns->max_namespaces;
	locker.Unlock();
	put_creds(&c);
	return value;
}


/*!	R5: /proc/sys/user/max_user_namespaces, Linux's per user namespace
	sysctl: it reads and sets the calling team's user namespace's limit.
	Writable with CAP_SYS_RESOURCE over that namespace (Linux's
	set_permissions() for the user.* table: 0644 then, 0444 otherwise).
*/
int64
renguin_userns_max_open(uint64 flags, const struct stat* fileStat,
	const char* procPath)
{
	bool closeOnExec = (flags & LX_O_CLOEXEC) != 0;
	uint64 access = flags & LX_O_ACCMODE;
	ns_creds opener;
	current_creds(&opener);
	if (access != LX_O_RDONLY && !capable(opener, opener.ns, 24)) {
		// CAP_SYS_RESOURCE
		put_creds(&opener);
		return -LX_EACCES;
	}
	char text[16];
	int length;
	{
		MutexLocker locker(sCountLock);
		length = snprintf(text, sizeof(text), "%" B_PRId32 "\n",
			opener.ns->max_namespaces);
	}
	proc_handle* handle = new_handle(HANDLE_MAX_USERNS,
		opener.ns == &sInitUserNS ? NULL : opener.ns, opener);
	put_creds(&opener);
	if (handle == NULL)
		return -LX_ENOMEM;
	int64 result = renguin_proc_content_fd(text, length, access, closeOnExec,
		fileStat, procPath, NULL, handle);
	if (result < 0)
		renguin_userns_handle_free(handle);
	return result;
}


static int64
write_max_namespaces(proc_handle* handle, const char* text)
{
	char* end;
	long value = strtol(text, &end, 10);
	while (*end == '\n' || *end == ' ')
		end++;
	if (end == text || *end != '\0' || value < 0 || value > 0x7fffffff)
		return -LX_EINVAL;
	renguin_userns* ns = real_ns(handle->ns);
	MutexLocker locker(sCountLock);
	ns->max_namespaces = (int32)value;
	return 0;
}


// #pragma mark - setns


/*!	R3a: setns() into a mount namespace (Linux's mntns_install()): the
	type 0 or CLONE_NEWNS; CAP_SYS_ADMIN over the user namespace that owns
	the target, and CAP_SYS_CHROOT and CAP_SYS_ADMIN in the caller's own
	(EPERM); a single-threaded caller, since Haiku's teams share their
	working directory and root (Linux: the fs_struct not shared, EINVAL).
	The team's root and working directory become the namespace's root.
	\a target NULL is the first table, which only a team capable over the
	first user namespace may join (rule 2.5: no other way back).
*/
static int64
setns_mnt(renguin_mntns* target, int type)
{
	renguin_team* data = renguin_current_team();
	Thread* thread = thread_get_current_thread();
	if (type != 0 && type != LX_CLONE_NEWNS)
		return -LX_EINVAL;
	if (data == NULL)
		return -LX_EINVAL;
	if (!renguin_userns_capable(LX_CAP_SYS_ADMIN,
			renguin_mntns_owner(target))
		|| !renguin_userns_capable(LX_CAP_SYS_CHROOT, data->userns)
		|| !renguin_userns_capable(LX_CAP_SYS_ADMIN, data->userns)) {
		return -LX_EPERM;
	}
	{
		MutexLocker locker(data->lock);
		if (!renguin_team_single_threaded_locked(thread->team, data))
			return -LX_EINVAL;
	}
	if (target == data->mntns)
		return 0;
	if (target == NULL) {
		// back to the first table: Linux allows it under the same rules.
		// R6 (review of PR #109, finding 4): it leaves a clone(CLONE_FS)
		// share, as setns() into a namespace does (renguin_mntns_join())
		renguin_fs_share_leave(data);
		renguin_mntns_team_gone(thread->team->id);
		{
			MutexLocker locker(data->lock);
			data->mntns = NULL;
		}
		struct vnode* root;
		if (vfs_get_vnode_from_path("/", true, &root) == B_OK) {
			vfs_set_root_vnode(root);
			vfs_put_vnode(root);
		}
		return 0;
	}
	// the root and working directory become the namespace's root
	if (renguin_mntns_join(target) != B_OK)
		return -LX_ENOMEM;
	return 0;
}


/*!	setns() into a user namespace (userns_install()). The other kinds come
	with R3 and R4: their descriptors do not exist yet, so any descriptor
	that is not a user namespace's is EINVAL, as Linux says for a
	descriptor that is no namespace.
*/
int64
renguin_sys_setns(int fd, int type)
{
	if (!fd_is_valid(fd, false))
		return -LX_EBADF;
	file_descriptor* descriptor;
	proc_handle* handle = renguin_proc_userns_handle(fd, &descriptor);
	if (handle == NULL)
		return -LX_EINVAL;
	if (handle->kind == HANDLE_NS_MNT) {
		renguin_mntns* target = renguin_mntns_acquire(handle->mntns);
		put_fd(descriptor);
		int64 result = setns_mnt(target, type);
		renguin_mntns_put(target);
		return result;
	}
	if (handle->kind == HANDLE_NS_SIMPLE) {
		// R4 PR B: utsns_install(), ipcns_install(), netns_install(),
		// cgroupns_install(): CAP_SYS_ADMIN over the namespace's owner and in
		// the caller's own user namespace; the type, if given, must match
		int32 simpleKind = handle->simple_kind;
		renguin_simplens* target = renguin_simplens_acquire(handle->simplens);
		put_fd(descriptor);
		static const int kTypes[RENGUIN_SIMPLE_NS_KINDS] = {
			LX_CLONE_NEWUTS, LX_CLONE_NEWIPC, LX_CLONE_NEWNET,
			LX_CLONE_NEWCGROUP
		};
		renguin_team* data = renguin_current_team();
		Thread* thread = thread_get_current_thread();
		int64 result = 0;
		if (type != 0 && type != kTypes[simpleKind])
			result = -LX_EINVAL;
		else if (data == NULL)
			result = -LX_EINVAL;
		else {
			// single-threaded only, as unshare() of these kinds (a
			// deviation: Linux changes the calling thread's)
			MutexLocker locker(data->lock);
			if (!renguin_team_single_threaded_locked(thread->team, data))
				result = -LX_EINVAL;
		}
		if (result != 0) {
			// refused above
		} else if (!renguin_userns_capable(LX_CAP_SYS_ADMIN,
				renguin_simplens_owner(target))
			|| !renguin_userns_capable(LX_CAP_SYS_ADMIN, data->userns)) {
			result = -LX_EPERM;
		} else
			result = renguin_simplens_join(simpleKind, target);
		renguin_simplens_put(target);
		return result;
	}
	if (handle->kind == HANDLE_NS_PID) {
		// R4: pidns_install(): CAP_SYS_ADMIN over the namespace's owner and
		// in the caller's own user namespace; then the caller's
		// pid_for_children becomes it (renguin_pidns_join() checks that it
		// is the caller's namespace or one below)
		renguin_pidns* target = renguin_pidns_acquire(handle->pidns);
		put_fd(descriptor);
		renguin_team* data = renguin_current_team();
		Thread* thread = thread_get_current_thread();
		int64 result = 0;
		if (type != 0 && type != LX_CLONE_NEWPID)
			result = -LX_EINVAL;
		else if (data == NULL)
			result = -LX_EINVAL;
		else {
			// R4 review, finding 1: from a single-threaded team only, as
			// for a user namespace (a deviation: Linux allows it), so that
			// no other thread forks while pid_for_children changes
			MutexLocker locker(data->lock);
			if (!renguin_team_single_threaded_locked(thread->team, data))
				result = -LX_EINVAL;
		}
		if (result != 0) {
			// refused above
		} else if (!renguin_userns_capable(LX_CAP_SYS_ADMIN,
				renguin_pidns_owner(target))
			|| !renguin_userns_capable(LX_CAP_SYS_ADMIN, data->userns)) {
			result = -LX_EPERM;
		} else
			result = renguin_pidns_join(target);
		renguin_pidns_put(target);
		return result;
	}
	if (handle->kind != HANDLE_NS_USER) {
		put_fd(descriptor);
		return -LX_EINVAL;
	}
	renguin_userns* target = renguin_userns_acquire(real_ns(handle->ns));
	put_fd(descriptor);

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
	// R6 (review of PR #109, finding 2): not while the file system
	// information is shared (Linux's userns_install(): fs->users != 1)
	if (result == 0 && renguin_fs_share_shared(data))
		result = -LX_EINVAL;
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
	data->secure_exec = false;
	if (!creds->valid) {
		// No record of what execve() saw: a thread that was confined only
		// after it (another thread's TSYNC, path.cpp's
		// renguin_exec_refresh()). Its set-uid bits are refused: the
		// effective IDs become the real ones (fail closed). Otherwise (a
		// native program's exec of a Linux one) Haiku's set-uid decision
		// stands, and AT_SECURE says whether it changed an ID.
		TeamLocker teamLocker(team);
		if (renguin_confined(data->initial_confinement)) {
			team->effective_uid = team->saved_set_uid = team->real_uid;
			team->effective_gid = team->saved_set_gid = team->real_gid;
		}
		data->secure_exec = team->effective_uid != team->real_uid
			|| team->effective_gid != team->real_gid;
		return;
	}
	data->cap_bounding = creds->bounding;
	data->cap_inheritable = creds->inheritable;
	data->securebits = creds->securebits & ~LX_SECBIT_KEEP_CAPS;

	const bool noNewPrivs = data->initial_confinement.no_new_privs;
	struct stat st;
	// \a fd is the kernel's descriptor of the image (foreign_exec_args::fd,
	// read with _kern_read()): stat it in the kernel's table. (R2 review:
	// this looked in the team's table, where the same number may be any
	// file the team kept open across the exec, a set-uid one included.)
	bool haveStat = vfs_read_stat(fd, NULL, false, &st, true) == B_OK;
	// R3a: and on a nosuid mount (Linux's mnt_may_suid()); R7: and for a
	// traced team (Linux's LSM_UNSAFE_PTRACE without CAP_SYS_PTRACE)
	bool ignore = noNewPrivs || !haveStat || creds->nosuid
		|| renguin_ptrace_team_traced(team->id);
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
	// AT_SECURE (cap_bprm_creds_from_file()'s secureexec): the new effective
	// IDs differ from the real ones, decided before a no_new_privs
	// downgrade, as Linux's is_setid is; or (below) capabilities gained by
	// a team whose real ID is not root in its namespace
	data->secure_exec = euid != ruid || egid != rgid;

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
		// "!__is_real(root_uid) && (effective || permitted grew over the
		// ambient set)": Renguin has no ambient set
		if (realID != 0 && (permitted != 0 || (!noRoot && effectiveID == 0)))
			data->secure_exec = true;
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


/*!	Whether the caller may read another team's /proc files that Linux
	guards with PTRACE_MODE_READ_FSCREDS (/proc/<pid>/ns/user, ...): R7's
	one check (ptrace.cpp, renguin_ptrace_may_access()): the same user of
	all of the target's IDs and a dumpable target, or CAP_SYS_PTRACE over
	its namespace; never a native team (section 5.1).
*/
bool
renguin_may_read_team(team_id pid)
{
	return renguin_ptrace_may_access(pid,
		RENGUIN_PTRACE_MODE_READ | RENGUIN_PTRACE_MODE_FSCREDS) == 0;
}
