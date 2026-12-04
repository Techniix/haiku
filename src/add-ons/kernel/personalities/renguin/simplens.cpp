/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * UTS, IPC, network and cgroup namespaces for Linux programs (batch 17, R4
 * PR B; docs/design/renguin-security-model.md section 4.4).
 *
 * Reuse (rule M-6): FreeBSD's Linuxulator has none of these namespaces
 * (unshare() and setns() are DUMMY() stubs; its clone() passes the flags by
 * unchecked). FreeBSD's jails (BSD-2-Clause) keep a host name per jail and
 * can restrict SysV IPC per jail (allow.sysvipc, and since 11.0 a separate
 * key space, sys/kern/sysv_*.c "prison" checks), and VNET gives a jail its
 * own network stack; those are the closest ideas, but the code sits on
 * FreeBSD's prison and vnet structures and could not be carried into a
 * Haiku kernel module. Renguin's own model, below, follows the same shape
 * as the jail's IPC separation: objects are the host's, and a namespace
 * owns a table of the ones it may name. The semantics are Linux 6.1's
 * (kernel/utsname.c, ipc/namespace.c, ipc/util.c, net/core/net_namespace.c,
 * kernel/cgroup/namespace.c, kernel/nsproxy.c); no Linux code is copied.
 *
 * The four kinds share one structure: an owner (the user namespace whose
 * CAP_SYS_ADMIN governs it), an nsfs inode number, a reference count, and
 * the kind's own state:
 *  - UTS: the host name and domain name;
 *  - IPC: the System V objects the namespace made (the host's XSI objects,
 *    created with IPC_PRIVATE) under the keys its programs asked for;
 *  - network: nothing but its identity: the rules that make it "loopback
 *    only" are in net.cpp, and its inode tags its abstract AF_UNIX names;
 *  - cgroup: nothing: /proc/<pid>/cgroup already shows "0::/".
 * Membership (team -> one namespace per kind) is a list keyed by team ID
 * that holds references, as for the other kinds, and survives an exec.
 */


#include "renguin.h"
#include "linux_defs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <KernelExport.h>

#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/sem.h>
#include <sys/shm.h>

#include <kernel.h>
#include <posix/xsi_message_queue.h>
#include <posix/xsi_semaphore.h>
#include <posix/xsi_shared_memory.h>
#include <syscalls.h>
#include <team.h>
#include <thread.h>
#include <util/AutoLock.h>
#include <util/ThreadAutoLock.h>


#define LX_CAP_SYS_ADMIN		21

static const int32 kMaxNamespaces = 16384;			// all four kinds
static const int32 kMaxNamespacesPerOwner = 1024;	// per kind and owner
static const uint32 kFirstInode = 0xd8000000;
static const uint32 kLastInode = 0xdfffffff;
static const uint32 kInitInodes[RENGUIN_SIMPLE_NS_KINDS] = {
	0xeffffffe,		// PROC_UTS_INIT_INO
	0xefffffff,		// PROC_IPC_INIT_INO
	0xeffffff9,		// the first network namespace (dynamic on Linux)
	0xeffffffb		// PROC_CGROUP_INIT_INO
};
static const char* const kKindNames[RENGUIN_SIMPLE_NS_KINDS] = {
	"uts", "ipc", "net", "cgroup"
};
static const int32 kMaxIpcObjects = 4096;	// per IPC namespace
static const int32 kMaxIpcObjectsPerUser = 16384;	// all IPC namespaces
static const int32 kIdHashSize = 512;


struct renguin_simplens;

struct ipc_object {
	ipc_object*		next;		// its namespace's list
	ipc_object*		id_next;	// sIpcIds' bucket (review fix round 2)
	struct renguin_simplens* ns;	// NULL: its namespace is gone and the
								// object is being removed
	int32			kind;		// RENGUIN_IPC_SHM, _SEM, _MSG
	int32			key;		// the namespace's key (IPC_PRIVATE: 0)
	int32			id;			// the host's ID
	uid_t			creator;	// host euid charged for it
	bool			removed;	// IPC_RMID: no longer found by key
};

struct renguin_simplens {
	int32				refs;
	int32				kind;
	uid_t				creator;	// host euid charged (review fix round 2)
	renguin_userns*		owner;		// with a reference (NULL: the first)
	uint32				inode;
	renguin_simplens*	live_next;
	// UTS
	char				hostname[65];
	char				domainname[65];
	// IPC
	ipc_object*			objects;
	int32				object_count;
};

struct simplens_member {
	simplens_member*	next;
	team_id				team;
	renguin_simplens*	ns[RENGUIN_SIMPLE_NS_KINDS];
};

static mutex sLock = MUTEX_INITIALIZER("renguin simple namespaces");
static int32 sCount = 0;		// read without the lock: 0 means none
static renguin_simplens* sLive = NULL;
static simplens_member* sMembers = NULL;
static uint32 sNextInode = kFirstInode;
static bool sInodesWrapped = false;

struct owner_count {
	owner_count*	next;
	renguin_userns*	owner;
	int32			counts[RENGUIN_SIMPLE_NS_KINDS];
};
static owner_count* sOwnerCounts = NULL;

/*!	Review fix round 2 (PR B review, finding 6): the namespaces each host
	user made in the first user namespace (where the owner chain ends), per
	kind, and the System V objects each host user made in IPC namespaces,
	all together.
*/
struct user_count {
	user_count*	next;
	uid_t		uid;
	int32		namespaces[RENGUIN_SIMPLE_NS_KINDS];
	int32		ipc_objects;
};
static user_count* sUserCounts = NULL;

// every IPC namespace's objects by ID, for the checks (finding 8), and how
// many there are (dead namespaces' included: read without the lock)
static ipc_object* sIpcIds[kIdHashSize];
static int32 sIpcIdsUsed = 0;


static user_count*
user_count_of(uid_t uid, bool create)
{
	for (user_count* entry = sUserCounts; entry != NULL; entry = entry->next) {
		if (entry->uid == uid)
			return entry;
	}
	if (!create)
		return NULL;
	user_count* entry = (user_count*)calloc(1, sizeof(user_count));
	if (entry == NULL)
		return NULL;
	entry->uid = uid;
	entry->next = sUserCounts;
	sUserCounts = entry;
	return entry;
}


static void
user_count_drop_if_empty(user_count* entry)
{
	if (entry == NULL || entry->ipc_objects > 0)
		return;
	for (int32 i = 0; i < RENGUIN_SIMPLE_NS_KINDS; i++) {
		if (entry->namespaces[i] > 0)
			return;
	}
	for (user_count** link = &sUserCounts; *link != NULL;
			link = &(*link)->next) {
		if (*link == entry) {
			*link = entry->next;
			free(entry);
			return;
		}
	}
}


static uid_t
current_euid()
{
	Team* team = thread_get_current_thread()->team;
	TeamLocker teamLocker(team);
	return team->effective_uid;
}


static inline uint32
id_bucket(int32 kind, int32 id)
{
	return ((uint32)id * 2654435761u + (uint32)kind) % kIdHashSize;
}


static ipc_object*
find_id_locked(int32 kind, int32 id)
{
	for (ipc_object* object = sIpcIds[id_bucket(kind, id)]; object != NULL;
			object = object->id_next) {
		if (object->kind == kind && object->id == id)
			return object;
	}
	return NULL;
}


static void
unhash_id_locked(ipc_object* object)
{
	for (ipc_object** link = &sIpcIds[id_bucket(object->kind, object->id)];
			*link != NULL; link = &(*link)->id_next) {
		if (*link == object) {
			*link = object->id_next;
			atomic_add(&sIpcIdsUsed, -1);
			return;
		}
	}
}


// #pragma mark - namespaces


static owner_count*
owner_count_of(renguin_userns* owner, bool create)
{
	for (owner_count* entry = sOwnerCounts; entry != NULL;
			entry = entry->next) {
		if (entry->owner == owner)
			return entry;
	}
	if (!create)
		return NULL;
	owner_count* entry = (owner_count*)calloc(1, sizeof(owner_count));
	if (entry == NULL)
		return NULL;
	entry->owner = owner;
	entry->next = sOwnerCounts;
	sOwnerCounts = entry;
	return entry;
}


/*!	Linux's inc_ucount() for one kind, up the owner chain, and (review fix
	round 2) for the host user \a uid at the top, as Linux charges the
	user in the initial user namespace; the lock is held.
*/
static status_t
charge_locked(renguin_userns* owner, int32 kind, int32 delta, uid_t uid)
{
	user_count* user = user_count_of(uid, delta > 0);
	if (delta > 0) {
		if (user == NULL)
			return B_NO_MEMORY;
		if (user->namespaces[kind] >= kMaxNamespacesPerOwner) {
			user_count_drop_if_empty(user);
			return ENOSPC;
		}
		if (sCount >= kMaxNamespaces) {
			user_count_drop_if_empty(user);
			return ENOSPC;
		}
		for (renguin_userns* level = owner; level != NULL;
				level = renguin_userns_parent(level)) {
			owner_count* entry = owner_count_of(level, false);
			if (entry != NULL
				&& entry->counts[kind] >= kMaxNamespacesPerOwner) {
				user_count_drop_if_empty(user);
				return ENOSPC;
			}
		}
		for (renguin_userns* level = owner; level != NULL;
				level = renguin_userns_parent(level)) {
			if (owner_count_of(level, true) == NULL)
				return B_NO_MEMORY;
		}
	}
	for (renguin_userns* level = owner; level != NULL;
			level = renguin_userns_parent(level)) {
		owner_count* entry = owner_count_of(level, false);
		if (entry != NULL)
			entry->counts[kind] += delta;
	}
	if (user != NULL) {
		user->namespaces[kind] += delta;
		user_count_drop_if_empty(user);
	}
	for (owner_count** link = &sOwnerCounts; *link != NULL;) {
		owner_count* entry = *link;
		bool empty = true;
		for (int32 i = 0; i < RENGUIN_SIMPLE_NS_KINDS; i++)
			empty &= entry->counts[i] <= 0;
		if (empty) {
			*link = entry->next;
			free(entry);
		} else
			link = &entry->next;
	}
	atomic_add(&sCount, delta);
	return B_OK;
}


static uint32
next_inode_locked()
{
	uint32 inode;
	bool inUse;
	do {
		inode = sNextInode;
		if (sNextInode == kLastInode) {
			sNextInode = kFirstInode;
			sInodesWrapped = true;
		} else
			sNextInode++;
		inUse = false;
		if (sInodesWrapped) {
			for (renguin_simplens* live = sLive; live != NULL;
					live = live->live_next) {
				if (live->inode == inode) {
					inUse = true;
					break;
				}
			}
		}
	} while (inUse);
	return inode;
}


renguin_simplens*
renguin_simplens_acquire(renguin_simplens* ns)
{
	if (ns != NULL)
		atomic_add(&ns->refs, 1);
	return ns;
}


//! Removes one host object as the kernel team (no permission check fails)
static void
remove_host_object(int32 kind, int32 id)
{
	switch (kind) {
		case RENGUIN_IPC_SHM:
			_user_xsi_shmctl(id, IPC_RMID, NULL);
			break;
		case RENGUIN_IPC_SEM:
			_user_xsi_semctl(id, 0, IPC_RMID, NULL);
			break;
		case RENGUIN_IPC_MSG:
			_user_xsi_msgctl(id, IPC_RMID, NULL);
			break;
	}
}


/*!	free_ipc_ns() (PR B review, finding 3): a dead namespace's objects are
	removed by a kernel thread, in the kernel team, whose IPC_RMID no
	permission check refuses (the team that put the last reference may be
	another user's). Until each is gone, its ID stays in sIpcIds with no
	namespace, so renguin_ipcns_check() refuses it to every team.
*/
static int32 sTeardownThreads = 0;
	// PR B review fix round 3: teardown threads still running, which the
	// module's UNINIT waits for (renguin_ipcns_uninit())


static status_t
ipc_teardown_thread(void* data)
{
	ipc_object* objects = (ipc_object*)data;
	while (objects != NULL) {
		ipc_object* object = objects;
		objects = object->next;
		if (!object->removed)
			remove_host_object(object->kind, object->id);
		MutexLocker locker(sLock);
		unhash_id_locked(object);
		user_count* user = user_count_of(object->creator, false);
		if (user != NULL) {
			user->ipc_objects--;
			user_count_drop_if_empty(user);
		}
		locker.Unlock();
		free(object);
	}
	atomic_add(&sTeardownThreads, -1);
	return B_OK;
}


static void
start_ipc_teardown(renguin_simplens* ns)
{
	ipc_object* objects;
	{
		MutexLocker locker(sLock);
		objects = ns->objects;
		ns->objects = NULL;
		for (ipc_object* object = objects; object != NULL;
				object = object->next) {
			object->ns = NULL;
		}
	}
	if (objects == NULL)
		return;
	atomic_add(&sTeardownThreads, 1);
	thread_id thread = spawn_kernel_thread(&ipc_teardown_thread,
		"renguin ipc namespace teardown", B_NORMAL_PRIORITY, objects);
	if (thread >= 0)
		resume_thread(thread);
	else {
		atomic_add(&sTeardownThreads, -1);
		dprintf("renguin: ipcns: no thread to remove a namespace's "
			"objects; they stay, and stay refused\n");
	}
}


/*!	The module's UNINIT (PR B review fix round 3): waits until every IPC
	namespace teardown thread has finished its work, so that none runs
	module code that is about to be unloaded. A thread decrements the count
	as its last step before it returns.
*/
void
renguin_ipcns_uninit()
{
	while (atomic_get(&sTeardownThreads) > 0)
		snooze(10000);
	// the return from ipc_teardown_thread() that may still follow
	thread_yield();
}


void
renguin_simplens_put(renguin_simplens* ns)
{
	if (ns == NULL || atomic_add(&ns->refs, -1) != 1)
		return;
	{
		MutexLocker locker(sLock);
		for (renguin_simplens** link = &sLive; *link != NULL;
				link = &(*link)->live_next) {
			if (*link == ns) {
				*link = ns->live_next;
				break;
			}
		}
		charge_locked(ns->owner, ns->kind, -1, ns->creator);
	}
	if (ns->kind == RENGUIN_NS_IPC)
		start_ipc_teardown(ns);
	if (ns->kind == RENGUIN_NS_NET) {
		// PR #108 review: its loopback ports go with it (a later namespace
		// given the same inode number must not find them)
		renguin_netns_ports_purge(ns->inode);
	}
	renguin_userns_put(ns->owner);
	free(ns);
}


//! The calling team's namespace of \a kind (borrowed), NULL for the first
static inline renguin_simplens*
current_ns(int32 kind)
{
	if (atomic_get(&sCount) == 0)
		return NULL;
	renguin_team* data = renguin_current_team();
	return data != NULL ? data->simplens[kind] : NULL;
}


/*!	A new namespace of \a kind owned by \a owner, a copy of \a from where
	the kind copies anything (UTS: the names, Linux's clone_uts_ns()).
	ENOSPC over the limits.
*/
static int64
create_ns(int32 kind, renguin_userns* owner, renguin_simplens* from,
	renguin_simplens** _ns)
{
	renguin_simplens* ns = (renguin_simplens*)calloc(1,
		sizeof(renguin_simplens));
	if (ns == NULL)
		return -LX_ENOMEM;
	{
		MutexLocker locker(sLock);
		ns->creator = current_euid();
		status_t status = charge_locked(owner, kind, 1, ns->creator);
		if (status != B_OK) {
			free(ns);
			return status == ENOSPC ? -LX_ENOSPC : -LX_ENOMEM;
		}
		ns->inode = next_inode_locked();
		ns->live_next = sLive;
		sLive = ns;
		if (kind == RENGUIN_NS_UTS) {
			strlcpy(ns->hostname, from != NULL ? from->hostname
				: RENGUIN_LINUX_HOSTNAME, sizeof(ns->hostname));
			strlcpy(ns->domainname, from != NULL ? from->domainname
				: "(none)", sizeof(ns->domainname));
		}
	}
	ns->refs = 1;
	ns->kind = kind;
	ns->owner = renguin_userns_acquire(owner);
	*_ns = ns;
	return 0;
}


static status_t
set_member(team_id team, renguin_simplens* const* namespaces)
{
	simplens_member* fresh = NULL;
	bool any = false;
	for (int32 i = 0; i < RENGUIN_SIMPLE_NS_KINDS; i++)
		any |= namespaces != NULL && namespaces[i] != NULL;
	if (any) {
		fresh = (simplens_member*)malloc(sizeof(simplens_member));
		if (fresh == NULL)
			return B_NO_MEMORY;
		fresh->team = team;
		for (int32 i = 0; i < RENGUIN_SIMPLE_NS_KINDS; i++)
			fresh->ns[i] = renguin_simplens_acquire(namespaces[i]);
	}
	simplens_member* old = NULL;
	{
		MutexLocker locker(sLock);
		for (simplens_member** link = &sMembers; *link != NULL;
				link = &(*link)->next) {
			if ((*link)->team == team) {
				old = *link;
				*link = old->next;
				break;
			}
		}
		if (fresh != NULL) {
			fresh->next = sMembers;
			sMembers = fresh;
		}
	}
	if (old != NULL) {
		for (int32 i = 0; i < RENGUIN_SIMPLE_NS_KINDS; i++)
			renguin_simplens_put(old->ns[i]);
		free(old);
	}
	return B_OK;
}


void
renguin_simplens_entered(renguin_team* data, team_id team)
{
	memset(data->simplens, 0, sizeof(data->simplens));
	if (atomic_get(&sCount) == 0)
		return;
	MutexLocker locker(sLock);
	for (simplens_member* member = sMembers; member != NULL;
			member = member->next) {
		if (member->team == team) {
			memcpy(data->simplens, member->ns, sizeof(data->simplens));
			return;
		}
	}
}


void
renguin_simplens_team_gone(team_id team)
{
	if (atomic_get(&sCount) == 0 && sMembers == NULL)
		return;
	set_member(team, NULL);
}


/*!	The fork hook: the child joins its parent's namespaces, or the ones
	clone() made for it (\a fresh, entries NULL where none).
*/
status_t
renguin_simplens_forked(team_id child, renguin_team* childData,
	renguin_team* parentData, renguin_simplens* const* fresh)
{
	renguin_simplens* namespaces[RENGUIN_SIMPLE_NS_KINDS];
	bool any = false;
	for (int32 i = 0; i < RENGUIN_SIMPLE_NS_KINDS; i++) {
		namespaces[i] = fresh != NULL && fresh[i] != NULL ? fresh[i]
			: parentData->simplens[i];
		any |= namespaces[i] != NULL;
	}
	memcpy(childData->simplens, namespaces, sizeof(childData->simplens));
	if (!any)
		return B_OK;
	status_t status = set_member(child, namespaces);
	if (status != B_OK)
		return status;
	// a team in a namespace other than the first is confined (rule 2.5)
	childData->initial_confinement.namespaced = true;
	return B_OK;
}


static uint64
kind_flag(int32 kind)
{
	switch (kind) {
		case RENGUIN_NS_UTS:	return 0x04000000;		// CLONE_NEWUTS
		case RENGUIN_NS_IPC:	return 0x08000000;		// CLONE_NEWIPC
		case RENGUIN_NS_NET:	return 0x40000000;		// CLONE_NEWNET
		case RENGUIN_NS_CGROUP:	return 0x02000000;		// CLONE_NEWCGROUP
	}
	return 0;
}


/*!	clone(): the namespaces \a flags asks for, for the child, owned by
	\a owner (the child's user namespace); CAP_SYS_ADMIN there. On error,
	nothing is left in \a fresh.
*/
int64
renguin_simplens_create_for_clone(uint64 flags, renguin_userns* owner,
	renguin_simplens** fresh)
{
	memset(fresh, 0, sizeof(renguin_simplens*) * RENGUIN_SIMPLE_NS_KINDS);
	bool any = false;
	for (int32 i = 0; i < RENGUIN_SIMPLE_NS_KINDS; i++)
		any |= (flags & kind_flag(i)) != 0;
	if (!any)
		return 0;
	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return -LX_EINVAL;
	if (!renguin_userns_capable(LX_CAP_SYS_ADMIN, owner))
		return -LX_EPERM;
	for (int32 i = 0; i < RENGUIN_SIMPLE_NS_KINDS; i++) {
		if ((flags & kind_flag(i)) == 0)
			continue;
		int64 result = create_ns(i, owner, data->simplens[i], &fresh[i]);
		if (result != 0) {
			renguin_simplens_put_all(fresh);
			return result;
		}
	}
	return 0;
}


void
renguin_simplens_put_all(renguin_simplens** namespaces)
{
	for (int32 i = 0; i < RENGUIN_SIMPLE_NS_KINDS; i++) {
		renguin_simplens_put(namespaces[i]);
		namespaces[i] = NULL;
	}
}


/*!	unshare(), second half (review fix round 2, PR B finding 7): the
	calling team moves into \a fresh (made before by
	renguin_simplens_create_for_clone(), before the user and PID namespaces
	changed, so that a refusal changes nothing); entries NULL keep the
	team's. Takes no reference of \a fresh's: the caller puts them after.
*/
int64
renguin_simplens_install(renguin_simplens* const* fresh)
{
	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return -LX_EINVAL;
	renguin_simplens* namespaces[RENGUIN_SIMPLE_NS_KINDS];
	bool any = false;
	for (int32 i = 0; i < RENGUIN_SIMPLE_NS_KINDS; i++) {
		namespaces[i] = fresh[i] != NULL ? fresh[i] : data->simplens[i];
		any |= fresh[i] != NULL;
	}
	if (!any)
		return 0;
	status_t status = set_member(thread_get_current_thread()->team->id,
		namespaces);
	if (status != B_OK)
		return -LX_ENOMEM;
	MutexLocker locker(data->lock);
	memcpy(data->simplens, namespaces, sizeof(data->simplens));
	data->initial_confinement.namespaced = true;
	renguin_thread* threadData = renguin_current_thread_data(true);
	if (threadData != NULL)
		threadData->confinement.namespaced = true;
	return 0;
}


/*!	setns() into \a target, checked by the caller (CAP_SYS_ADMIN over its
	owner and in the caller's user namespace): the calling team's
	namespace of that kind becomes it, as utsns_install(), ipcns_install(),
	netns_install() and cgroupns_install().
*/
int64
renguin_simplens_join(int32 kind, renguin_simplens* target)
{
	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return -LX_EINVAL;
	renguin_simplens* namespaces[RENGUIN_SIMPLE_NS_KINDS];
	memcpy(namespaces, data->simplens, sizeof(namespaces));
	namespaces[kind] = target;
	if (set_member(thread_get_current_thread()->team->id, namespaces) != B_OK)
		return -LX_ENOMEM;
	MutexLocker locker(data->lock);
	data->simplens[kind] = target;
	if (target != NULL) {
		data->initial_confinement.namespaced = true;
		renguin_thread* threadData = renguin_current_thread_data(true);
		if (threadData != NULL)
			threadData->confinement.namespaced = true;
	}
	return 0;
}


// #pragma mark - /proc


//! The kind named \a name ("uts", "ipc", "net", "cgroup"), or -1
int32
renguin_simplens_kind(const char* name)
{
	for (int32 i = 0; i < RENGUIN_SIMPLE_NS_KINDS; i++) {
		if (strcmp(name, kKindNames[i]) == 0)
			return i;
	}
	return -1;
}


const char*
renguin_simplens_kind_name(int32 kind)
{
	return kKindNames[kind];
}


//! /proc/<pid>/ns/<kind>: the team's namespace, with a reference
renguin_simplens*
renguin_simplens_acquire_of(team_id team, int32 kind)
{
	if (atomic_get(&sCount) == 0)
		return NULL;
	MutexLocker locker(sLock);
	for (simplens_member* member = sMembers; member != NULL;
			member = member->next) {
		if (member->team == team)
			return renguin_simplens_acquire(member->ns[kind]);
	}
	return NULL;
}


uint32
renguin_simplens_inode(int32 kind, const renguin_simplens* ns)
{
	return ns != NULL ? ns->inode : kInitInodes[kind];
}


renguin_userns*
renguin_simplens_owner(const renguin_simplens* ns)
{
	return ns != NULL ? ns->owner : NULL;
}


// #pragma mark - UTS


void
renguin_uts_names(char* hostname, size_t hostSize, char* domainname,
	size_t domainSize)
{
	renguin_simplens* ns = current_ns(RENGUIN_NS_UTS);
	if (ns == NULL) {
		strlcpy(hostname, RENGUIN_LINUX_HOSTNAME, hostSize);
		strlcpy(domainname, "(none)", domainSize);
		return;
	}
	MutexLocker locker(sLock);
	strlcpy(hostname, ns->hostname, hostSize);
	strlcpy(domainname, ns->domainname, domainSize);
}


/*!	sethostname() and setdomainname(): at most 64 bytes (EINVAL);
	CAP_SYS_ADMIN over the UTS namespace's owner (EPERM). In the first
	namespace they are EPERM for every caller: Haiku's name is not a Linux
	program's to change (section 4.4, a deviation for root).
*/
int64
renguin_sys_set_uts_name(uint64 name, int64 length, bool domain)
{
	if (length < 0 || length > 64)
		return -LX_EINVAL;
	renguin_simplens* ns = current_ns(RENGUIN_NS_UTS);
	if (ns == NULL || !renguin_userns_capable(LX_CAP_SYS_ADMIN, ns->owner))
		return -LX_EPERM;
	char text[65];
	if (length > 0 && renguin_copy_in(text, name, length) != B_OK)
		return -LX_EFAULT;
	text[length] = '\0';
	MutexLocker locker(sLock);
	strlcpy(domain ? ns->domainname : ns->hostname, text, 65);
	return 0;
}


// #pragma mark - IPC


/*!	shmget(), semget(), msgget() inside an IPC namespace: the key is looked
	up in the namespace's own table; a new object is the host's, made with
	IPC_PRIVATE, so no key of the host's (or of another namespace) is ever
	found. \a create makes one (the host call with \a flags, IPC_PRIVATE).
	Returns the ID, or a negative Linux errno. Outside a namespace,
	\a create is called with the key as given.
*/
int64
renguin_ipcns_get(int32 kind, int32 key, int flags,
	int (*create)(key_t key, int flags, void* cookie), void* cookie,
	int64 (*fits)(int32 id, int flags, void* cookie))
{
	renguin_simplens* ns = current_ns(RENGUIN_NS_IPC);
	if (ns == NULL)
		return renguin_encode(create((key_t)key, flags, cookie));

	if (key != IPC_PRIVATE) {
		int32 found = -1;
		{
			MutexLocker locker(sLock);
			for (ipc_object* object = ns->objects; object != NULL;
					object = object->next) {
				if (object->kind == kind && object->key == key
					&& !object->removed) {
					found = object->id;
					break;
				}
			}
		}
		if (found >= 0) {
			if ((flags & (IPC_CREAT | IPC_EXCL)) == (IPC_CREAT | IPC_EXCL))
				return -LX_EEXIST;
			// review fix round 2 (finding 8): Linux's size and permission
			// checks of an existing object (EINVAL, EACCES)
			if (fits != NULL) {
				int64 check = fits(found, flags, cookie);
				if (check != 0)
					return check;
			}
			return found;
		}
		if ((flags & IPC_CREAT) == 0)
			return -LX_ENOENT;
	}
	ipc_object* object = (ipc_object*)calloc(1, sizeof(ipc_object));
	if (object == NULL)
		return -LX_ENOMEM;
	uid_t uid = current_euid();
	{
		// counted before the object is made, so that the limits hold under
		// one lock (review fix round 2)
		MutexLocker locker(sLock);
		user_count* user = user_count_of(uid, true);
		if (ns->object_count >= kMaxIpcObjects || user == NULL
			|| user->ipc_objects >= kMaxIpcObjectsPerUser) {
			user_count_drop_if_empty(user);
			locker.Unlock();
			free(object);
			return -LX_ENOSPC;
		}
		ns->object_count++;
		user->ipc_objects++;
	}
	int id = create(IPC_PRIVATE, flags | IPC_CREAT, cookie);
	MutexLocker locker(sLock);
	if (id < 0) {
		ns->object_count--;
		user_count* user = user_count_of(uid, false);
		if (user != NULL) {
			user->ipc_objects--;
			user_count_drop_if_empty(user);
		}
		locker.Unlock();
		free(object);
		return renguin_encode(id);
	}
	// a racing get of the same key made one first: keep that one
	if (key != IPC_PRIVATE) {
		for (ipc_object* other = ns->objects; other != NULL;
				other = other->next) {
			if (other->kind == kind && other->key == key && !other->removed) {
				ns->object_count--;
				user_count* user = user_count_of(uid, false);
				if (user != NULL) {
					user->ipc_objects--;
					user_count_drop_if_empty(user);
				}
				int32 otherID = other->id;
				locker.Unlock();
				free(object);
				remove_host_object(kind, id);
				if ((flags & IPC_EXCL) != 0)
					return -LX_EEXIST;
				return otherID;
			}
		}
	}
	object->ns = ns;
	object->kind = kind;
	object->key = key;
	object->id = id;
	object->creator = uid;
	object->next = ns->objects;
	ns->objects = object;
	object->id_next = sIpcIds[id_bucket(kind, id)];
	sIpcIds[id_bucket(kind, id)] = object;
	atomic_add(&sIpcIdsUsed, 1);
	return id;
}


/*!	Whether the calling team may name the System V object \a id of \a kind:
	inside an IPC namespace only the namespace's own; outside, none that an
	IPC namespace owns. On success *_key is the namespace's key for it (for
	IPC_STAT), else left alone.
*/
bool
renguin_ipcns_check(int32 kind, int32 id, int32* _key)
{
	if (atomic_get(&sCount) == 0 && atomic_get(&sIpcIdsUsed) == 0)
		return true;
	renguin_simplens* ns = current_ns(RENGUIN_NS_IPC);
	MutexLocker locker(sLock);
	ipc_object* object = find_id_locked(kind, id);
	if (object == NULL)
		return ns == NULL;
	// a dead namespace's object (ns NULL) is refused to everyone
	if (object->ns == NULL || object->ns != ns)
		return false;
	if (_key != NULL)
		*_key = object->key;
	return true;
}


//! IPC_RMID succeeded: the key no longer finds the object
void
renguin_ipcns_removed(int32 kind, int32 id)
{
	renguin_simplens* ns = current_ns(RENGUIN_NS_IPC);
	if (ns == NULL)
		return;
	MutexLocker locker(sLock);
	for (ipc_object** link = &ns->objects; *link != NULL;
			link = &(*link)->next) {
		ipc_object* object = *link;
		if (object->kind == kind && object->id == id) {
			*link = object->next;
			ns->object_count--;
			unhash_id_locked(object);
			user_count* user = user_count_of(object->creator, false);
			if (user != NULL) {
				user->ipc_objects--;
				user_count_drop_if_empty(user);
			}
			free(object);
			return;
		}
	}
}


// #pragma mark - network


bool
renguin_netns_active()
{
	return current_ns(RENGUIN_NS_NET) != NULL;
}


//! The calling team's network namespace's inode (abstract AF_UNIX names)
uint32
renguin_netns_inode()
{
	return renguin_simplens_inode(RENGUIN_NS_NET, current_ns(RENGUIN_NS_NET));
}
