/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * PID namespaces and process descriptors for Linux programs (batch 17, R4;
 * docs/design/renguin-security-model.md sections 4.4 and 4.5).
 *
 * Reuse (rule M-6): FreeBSD's Linuxulator has no PID namespaces (clone()
 * passes CLONE_NEWPID by unchecked, unshare() and setns() are DUMMY()
 * stubs in sys/compat/linux/linux_dummy.c), and illumos zones show global
 * pids filtered by zone rather than a numbering of their own, so there
 * was no MIT- or BSD-licensed code to adapt. The semantics are Linux
 * 6.1's, written from kernel/pid_namespace.c (create_pid_namespace(),
 * zap_pid_ns_processes(), pidns_install()), kernel/pid.c (alloc_pid(),
 * pid_nr_ns()), kernel/signal.c (kill_something_info(),
 * sig_task_ignored()), kernel/fork.c (copy_process(), CLONE_PIDFD) and
 * kernel/pid.c's pidfd_open()/pidfd_getfd(); no Linux code is copied. The
 * process descriptor itself is the kernel's (src/system/kernel/events/
 * pidfd.cpp, modelled on FreeBSD's procdesc), shared with native programs
 * (roadmap F-69, decision A-8).
 *
 * The model. Haiku's team and thread IDs are global and stay the kernel's
 * IDs: nothing here changes which team a call reaches once it is
 * translated. A namespace keeps a table from host IDs to its own numbers:
 * a team made in a namespace gets a number in it and in every namespace
 * above it (Linux's struct pid has one upid per level), when it is forked;
 * a thread gets one the first time a namespace has to name it (gettid(),
 * /proc/<pid>/task, a robust futex), and loses it when it exits. A team's
 * number stays after it has exited, until its parent waits for it through
 * Renguin, or the parent is gone, so that wait*() and SIGCHLD can still
 * name it. The view of a team in the first namespace is the host ID, as
 * before.
 *
 * Every call that names a pid takes the caller's view (section 4.4's
 * table); a pid that has no number in the caller's namespace does not
 * exist there (ESRCH, or 0 where Linux shows 0 for a process outside).
 */


#include "renguin.h"
#include "linux_defs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <KernelExport.h>

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>

#include <kernel.h>
#include <ksignal.h>
#include <pidfd.h>
#include <team.h>
#include <thread.h>
#include <util/AutoLock.h>
#include <util/ThreadAutoLock.h>


#define LX_CAP_SYS_ADMIN		21
#define LX_ECHILD				10
#define LX_SI_TKILL				(-6)

static const int32 kMaxLevel = 32;				// MAX_PID_NS_LEVEL
static const int32 kMaxNamespaces = 16384;		// as user namespaces
static const int32 kMaxNamespacesPerOwner = 1024;
static const int32 kPidMax = 4194304;			// PID_MAX_LIMIT
static const int32 kMaxEntries = 32768;			// pid_max's default
static const uint32 kInitInode = 0xeffffffc;	// PROC_PID_INIT_INO
static const uint32 kFirstInode = 0xe0000000;	// below the mount
static const uint32 kLastInode = 0xe7ffffff;	// namespaces' range


/*!	One number in one namespace. A team's entry (\a is_team) lives from its
	fork until it has been waited for; a thread's from the first time the
	namespace names it until it exits.
*/
struct pid_entry {
	pid_entry*	next;
	int32		host;		// Haiku's team or thread ID
	int32		local;		// the number in this namespace
	team_id		team;		// the team \a host is, or belongs to
	team_id		parent;		// teams: who waits for it (-1: nobody)
	bool		is_team;
	bool		dead;		// teams: exited, not waited for yet
};

struct renguin_pidns {
	int32			refs;
	renguin_pidns*	parent;		// NULL: made in the first
	int32			level;		// 1 for one made in the first
	renguin_userns*	owner;		// with a reference (NULL: the first)
	uint32			inode;
	team_id			init;		// pid 1's host ID, -1 until it exists
	bool			init_gone;	// pid 1 exited: no more forks (ENOMEM)
	bool			init_watched;
	int32			next_local;
	int32			count;
	pid_entry*		entries;
	renguin_pidns*	live_next;	// sLive
	renguin_pidns*	live_previous;
};


/*!	Which namespace each team is in, and in which its children are made
	(Linux's task_active_pid_ns() and nsproxy->pid_ns_for_children), for
	the teams that have either other than the first. Keyed by team ID, it
	survives an exec of a Linux program, as userns.cpp's does. The list
	holds a reference to both.
*/
struct pidns_member {
	pidns_member*	next;
	team_id			team;
	renguin_pidns*	ns;
	renguin_pidns*	children;
};

// One lock for every table, the members and the counts: a pid namespace
// holds few teams, and the calls that change them (fork, exit, wait) are
// not frequent. Never held while a signal is sent or a team is locked.
static mutex sLock = MUTEX_INITIALIZER("renguin pidns");
static int32 sNamespaceCount = 0;		// read without the lock: 0 means
										// no translation anywhere
static renguin_pidns* sLive = NULL;
static pidns_member* sMembers = NULL;
static uint32 sNextInode = kFirstInode;
static bool sInodesWrapped = false;

struct owner_count {
	owner_count*	next;
	renguin_userns*	owner;
	int32			count;
};
static owner_count* sOwnerCounts = NULL;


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


/*!	Charges one namespace to \a owner and every user namespace above it, as
	Linux's inc_pid_namespaces() (inc_ucount() walks up); the lock is held.
	ENOSPC over a limit, nothing charged then.
*/
static status_t
charge_locked(renguin_userns* owner, int32 delta)
{
	if (delta > 0) {
		if (sNamespaceCount >= kMaxNamespaces)
			return ENOSPC;
		for (renguin_userns* level = owner; level != NULL;
				level = renguin_userns_parent(level)) {
			owner_count* entry = owner_count_of(level, false);
			if (entry != NULL && entry->count >= kMaxNamespacesPerOwner)
				return ENOSPC;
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
			entry->count += delta;
	}
	for (owner_count** link = &sOwnerCounts; *link != NULL;) {
		owner_count* entry = *link;
		if (entry->count <= 0) {
			*link = entry->next;
			free(entry);
		} else
			link = &entry->next;
	}
	atomic_add(&sNamespaceCount, delta);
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
			for (renguin_pidns* live = sLive; live != NULL;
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


static renguin_pidns*
acquire(renguin_pidns* ns)
{
	if (ns != NULL)
		atomic_add(&ns->refs, 1);
	return ns;
}


renguin_pidns*
renguin_pidns_acquire(renguin_pidns* ns)
{
	return acquire(ns);
}


void
renguin_pidns_put(renguin_pidns* ns)
{
	while (ns != NULL) {
		if (atomic_add(&ns->refs, -1) != 1)
			return;
		renguin_pidns* parent = ns->parent;
		renguin_userns* owner = ns->owner;
		{
			MutexLocker locker(sLock);
			if (ns->live_previous != NULL)
				ns->live_previous->live_next = ns->live_next;
			else
				sLive = ns->live_next;
			if (ns->live_next != NULL)
				ns->live_next->live_previous = ns->live_previous;
			charge_locked(owner, -1);
		}
		while (ns->entries != NULL) {
			pid_entry* entry = ns->entries;
			ns->entries = entry->next;
			free(entry);
		}
		free(ns);
		renguin_userns_put(owner);
		ns = parent;
	}
}


/*!	A new namespace below \a parent (NULL: the first), owned by \a owner.
	Linux's create_pid_namespace(): ENOSPC beyond 32 levels or the counts.
*/
static int64
create_ns(renguin_pidns* parent, renguin_userns* owner, renguin_pidns** _ns)
{
	int32 level = parent != NULL ? parent->level + 1 : 1;
	if (level > kMaxLevel)
		return -LX_ENOSPC;
	renguin_pidns* ns = (renguin_pidns*)calloc(1, sizeof(renguin_pidns));
	if (ns == NULL)
		return -LX_ENOMEM;
	{
		MutexLocker locker(sLock);
		status_t status = charge_locked(owner, 1);
		if (status != B_OK) {
			free(ns);
			return status == ENOSPC ? -LX_ENOSPC : -LX_ENOMEM;
		}
		ns->inode = next_inode_locked();
		ns->live_previous = NULL;
		ns->live_next = sLive;
		if (sLive != NULL)
			sLive->live_previous = ns;
		sLive = ns;
	}
	ns->refs = 1;
	ns->parent = acquire(parent);
	ns->level = level;
	ns->owner = renguin_userns_acquire(owner);
	ns->init = -1;
	ns->next_local = 1;
	*_ns = ns;
	return 0;
}


// #pragma mark - tables


static pid_entry*
find_host_locked(renguin_pidns* ns, int32 host)
{
	for (pid_entry* entry = ns->entries; entry != NULL; entry = entry->next) {
		if (entry->host == host)
			return entry;
	}
	return NULL;
}


static pid_entry*
find_local_locked(renguin_pidns* ns, int32 local)
{
	for (pid_entry* entry = ns->entries; entry != NULL; entry = entry->next) {
		if (entry->local == local)
			return entry;
	}
	return NULL;
}


//! Linux's alloc_pid() for one level: the next free number, cyclic.
static pid_entry*
add_entry_locked(renguin_pidns* ns, int32 host, team_id team, team_id parent,
	bool isTeam)
{
	if (ns->count >= kMaxEntries)
		return NULL;
	pid_entry* entry = (pid_entry*)malloc(sizeof(pid_entry));
	if (entry == NULL)
		return NULL;
	int32 local;
	do {
		local = ns->next_local;
		ns->next_local = local >= kPidMax - 1 ? 2 : local + 1;
	} while (find_local_locked(ns, local) != NULL);
	entry->host = host;
	entry->local = local;
	entry->team = team;
	entry->parent = parent;
	entry->is_team = isTeam;
	entry->dead = false;
	entry->next = ns->entries;
	ns->entries = entry;
	ns->count++;
	return entry;
}


static void
remove_entries_locked(renguin_pidns* ns, bool (*match)(pid_entry*, int32),
	int32 value)
{
	for (pid_entry** link = &ns->entries; *link != NULL;) {
		pid_entry* entry = *link;
		if (match(entry, value)) {
			*link = entry->next;
			ns->count--;
			free(entry);
		} else
			link = &entry->next;
	}
}


static bool
match_host(pid_entry* entry, int32 host)
{
	return entry->host == host;
}


static bool
match_thread_of(pid_entry* entry, int32 team)
{
	return !entry->is_team && entry->team == team;
}


static bool
match_dead_host(pid_entry* entry, int32 host)
{
	return entry->is_team && entry->dead && entry->host == host;
}


// #pragma mark - membership


static pidns_member*
member_locked(team_id team)
{
	for (pidns_member* member = sMembers; member != NULL;
			member = member->next) {
		if (member->team == team)
			return member;
	}
	return NULL;
}


/*!	\a team is in \a ns and makes its children in \a children (either NULL:
	the first), with references of its own.
*/
static status_t
set_member(team_id team, renguin_pidns* ns, renguin_pidns* children)
{
	pidns_member* fresh = NULL;
	if (ns != NULL || children != NULL) {
		fresh = (pidns_member*)malloc(sizeof(pidns_member));
		if (fresh == NULL)
			return B_NO_MEMORY;
		fresh->team = team;
		fresh->ns = acquire(ns);
		fresh->children = acquire(children);
	}
	pidns_member* old = NULL;
	{
		MutexLocker locker(sLock);
		for (pidns_member** link = &sMembers; *link != NULL;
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
		renguin_pidns_put(old->ns);
		renguin_pidns_put(old->children);
		free(old);
	}
	return B_OK;
}


void
renguin_pidns_init()
{
}


//! The calling team's namespace (borrowed: its membership holds it).
static inline renguin_pidns*
current_ns()
{
	if (atomic_get(&sNamespaceCount) == 0)
		return NULL;
	renguin_team* data = renguin_current_team();
	return data != NULL ? data->pidns : NULL;
}


bool
renguin_pidns_active()
{
	return current_ns() != NULL;
}


/*!	exec of a Linux program: the new data takes the team's namespaces and
	its own number from the membership (userns.cpp's pattern).
*/
void
renguin_pidns_entered(renguin_team* data, team_id team)
{
	data->pidns = NULL;
	data->pidns_children = NULL;
	data->ns_pid = team;
	if (atomic_get(&sNamespaceCount) == 0)
		return;
	MutexLocker locker(sLock);
	pidns_member* member = member_locked(team);
	if (member == NULL)
		return;
	data->pidns = member->ns;
	data->pidns_children = member->children;
	if (member->ns != NULL) {
		pid_entry* entry = find_host_locked(member->ns, team);
		if (entry != NULL)
			data->ns_pid = entry->local;
	}
}


// #pragma mark - translation


/*!	\a host as \a ns sees it: its number, 0 if it has none. A thread of a
	team the namespace holds gets its number now. The lock is held.
*/
static int32
view_locked(renguin_pidns* ns, int32 host)
{
	if (ns == NULL || host <= 0)
		return host;
	pid_entry* entry = find_host_locked(ns, host);
	if (entry != NULL)
		return entry->local;
	// A thread: numbered the first time the namespace names it, if its
	// team is in the namespace.
	Thread* thread = Thread::Get(host);
	if (thread == NULL)
		return 0;
	team_id team = thread->team->id;
	thread->ReleaseReference();
	pid_entry* teamEntry = find_host_locked(ns, team);
	if (teamEntry == NULL || teamEntry->dead)
		return 0;
	entry = add_entry_locked(ns, host, team, -1, false);
	return entry != NULL ? entry->local : 0;
}


int32
renguin_pid_view(int32 host)
{
	renguin_pidns* ns = current_ns();
	if (ns == NULL)
		return host;
	MutexLocker locker(sLock);
	return view_locked(ns, host);
}


int32
renguin_pid_host(int32 local)
{
	renguin_pidns* ns = current_ns();
	if (ns == NULL)
		return local;
	if (local <= 0)
		return -1;
	MutexLocker locker(sLock);
	pid_entry* entry = find_local_locked(ns, local);
	return entry != NULL ? entry->host : -1;
}


/*!	A thread's own ID as its team's namespace sees it: what glibc keeps in
	its thread descriptor and writes into futex words (PI owners, robust
	lists), and what gettid() returns.
*/
int32
renguin_self_tid(Thread* thread)
{
	renguin_team* data = (renguin_team*)thread->team->personality_data;
	if (data == NULL || data->pidns == NULL)
		return thread->id;
	if (thread == thread->team->main_thread || thread->id == thread->team->id)
		return data->ns_pid;
	MutexLocker locker(sLock);
	return view_locked(data->pidns, thread->id);
}


int32
renguin_pid_parent_view()
{
	Team* team = thread_get_current_thread()->team;
	team_id parent;
	{
		TeamLocker teamLocker(team);
		parent = team->parent != NULL ? team->parent->id : 0;
	}
	renguin_pidns* ns = current_ns();
	if (ns == NULL)
		return parent;
	MutexLocker locker(sLock);
	int32 local = view_locked(ns, parent);
	if (local != 0)
		return local;
	// A parent outside the namespace is 0, as on Linux (pid 1's, or that of
	// a team made after setns()). A team whose parent died was re-parented
	// (Haiku: to the kernel team), and Linux would show its namespace's
	// reaper, pid 1.
	if (parent == team_get_kernel_team_id() && ns->init != team->id)
		return 1;
	return 0;
}


// #pragma mark - fork, exit, wait


/*!	clone(CLONE_NEWPID): a new namespace for the child, below the caller's
	pid_for_children, owned by \a owner (the child's user namespace).
	copy_pid_ns(): EINVAL if the caller's pid_for_children is not its own
	namespace (after unshare(CLONE_NEWPID)); CAP_SYS_ADMIN in \a owner.
*/
int64
renguin_pidns_create_for_clone(renguin_userns* owner, renguin_pidns** _ns)
{
	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return -LX_EINVAL;
	if (data->pidns_children != data->pidns)
		return -LX_EINVAL;
	if (!renguin_userns_capable(LX_CAP_SYS_ADMIN, owner))
		return -LX_EPERM;
	return create_ns(data->pidns, owner, _ns);
}


/*!	unshare(CLONE_NEWPID): the caller's later children are made in a new
	namespace below its own, whose first child is pid 1. \a newUserNamespace:
	the same call made a user namespace, which then owns it.
*/
int64
renguin_pidns_unshare()
{
	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return -LX_EINVAL;
	if (data->pidns_children != data->pidns)
		return -LX_EINVAL;
	if (!renguin_userns_capable(LX_CAP_SYS_ADMIN, data->userns))
		return -LX_EPERM;
	renguin_pidns* ns;
	int64 result = create_ns(data->pidns, data->userns, &ns);
	if (result != 0)
		return result;
	team_id team = thread_get_current_thread()->team->id;
	status_t status = set_member(team, data->pidns, ns);
	renguin_pidns_put(ns);
	if (status != B_OK)
		return -LX_ENOMEM;
	MutexLocker locker(data->lock);
	data->pidns_children = ns;
	return 0;
}


/*!	Fork hook (in the parent, before the child runs): the child joins
	\a newNS (clone(CLONE_NEWPID)) or its parent's pid_for_children, and
	gets a number there and in every namespace above. The first team of a
	namespace is its pid 1; once pid 1 has gone, no team can be made there
	(Linux: ENOMEM).
*/
status_t
renguin_pidns_forked(Team* parent, Team* child, renguin_team* childData,
	renguin_team* parentData, renguin_pidns* newNS)
{
	renguin_pidns* ns = newNS != NULL ? newNS : parentData->pidns_children;
	childData->pidns = NULL;
	childData->pidns_children = NULL;
	childData->ns_pid = child->id;
	if (ns == NULL)
		return B_OK;

	status_t status = set_member(child->id, ns, ns);
	if (status != B_OK)
		return status;
	MutexLocker locker(sLock);
	// renguin_pidns_fork_check() refused this before the fork; pid 1 died
	// since: the child is made, numbered, and killed when it is started
	// (renguin_pidns_child_started()), since a failing fork hook would
	// leave the half-made team behind
	int32 local = 0;
	for (renguin_pidns* level = ns; level != NULL; level = level->parent) {
		pid_entry* entry = add_entry_locked(level, child->id, child->id,
			parent->id, true);
		if (entry == NULL) {
			for (renguin_pidns* undo = ns; undo != level;
					undo = undo->parent) {
				remove_entries_locked(undo, &match_host, child->id);
			}
			locker.Unlock();
			set_member(child->id, NULL, NULL);
			return B_NO_MEMORY;
		}
		if (level == ns)
			local = entry->local;
	}
	if (ns->init < 0 && !ns->init_gone) {
		ns->init = child->id;
		// pid 1 is numbered 1, whatever was handed out before
		pid_entry* entry = find_host_locked(ns, child->id);
		if (entry != NULL && entry->local != 1
			&& find_local_locked(ns, 1) == NULL) {
			entry->local = 1;
		}
		local = 1;
	}
	childData->pidns = ns;
	childData->pidns_children = ns;
	childData->ns_pid = local;
	// a team in a PID namespace is confined (rule 2.5): it cannot exec a
	// native program, which would leave the namespace's bookkeeping
	childData->initial_confinement.namespaced = true;
	return B_OK;
}


static void zap_namespace(renguin_pidns* ns);


static void
init_gone_hook(team_id team, void* data)
{
	renguin_pidns* ns = (renguin_pidns*)data;
	zap_namespace(ns);
	renguin_pidns_put(ns);
}


/*!	After a successful fork, in the parent: if the child is a namespace's
	pid 1, its death is watched (start_watching_team() needs the team in
	the team table, which the fork hook runs before).
*/
/*!	Before a fork (in the parent): ENOMEM if the team would be made in a
	namespace whose pid 1 has exited (Linux's alloc_pid() without
	PIDNS_ADDING), or one of whose levels is full.
*/
int64
renguin_pidns_fork_check(struct renguin_pidns* newNS)
{
	if (newNS != NULL || atomic_get(&sNamespaceCount) == 0)
		return 0;
	renguin_team* data = renguin_current_team();
	renguin_pidns* ns = data != NULL ? data->pidns_children : NULL;
	if (ns == NULL)
		return 0;
	MutexLocker locker(sLock);
	if (ns->init_gone)
		return -LX_ENOMEM;
	for (renguin_pidns* level = ns; level != NULL; level = level->parent) {
		if (level->count >= kMaxEntries)
			return -LX_ENOMEM;
	}
	return 0;
}


void
renguin_pidns_child_started(team_id child)
{
	if (atomic_get(&sNamespaceCount) == 0)
		return;
	renguin_pidns* ns = NULL;
	{
		MutexLocker locker(sLock);
		pidns_member* member = member_locked(child);
		if (member == NULL || member->ns == NULL)
			return;
		if (member->ns->init_gone) {
			// made while pid 1 was dying: it ends as the namespace's
			// other teams did
			locker.Unlock();
			Signal signal(SIGKILL, SI_USER, B_OK, team_get_kernel_team_id());
			send_signal_to_team_id(child, signal, 0);
			return;
		}
		if (member->ns->init != child || member->ns->init_watched)
			return;
		ns = acquire(member->ns);
		ns->init_watched = true;
	}
	if (start_watching_team(child, &init_gone_hook, ns) != B_OK)
		init_gone_hook(child, ns);
}


/*!	Linux's zap_pid_ns_processes(): pid 1 has exited. No team can be made
	in the namespace any more, and every team in it, at any level below,
	ends with SIGKILL.
*/
static void
zap_namespace(renguin_pidns* ns)
{
	team_id* teams = NULL;
	int32 count = 0;
	{
		MutexLocker locker(sLock);
		ns->init_gone = true;
		teams = (team_id*)malloc(sizeof(team_id) * (ns->count + 1));
		if (teams != NULL) {
			for (pid_entry* entry = ns->entries; entry != NULL;
					entry = entry->next) {
				if (entry->is_team && !entry->dead && entry->host != ns->init)
					teams[count++] = entry->host;
			}
		}
	}
	if (teams == NULL) {
		dprintf("renguin: pidns: no memory to end a namespace's teams\n");
		return;
	}
	for (int32 i = 0; i < count; i++) {
		Signal signal(SIGKILL, SI_USER, B_OK, team_get_kernel_team_id());
		send_signal_to_team_id(teams[i], signal, 0);
	}
	free(teams);
}


/*!	A team leaves the personality (renguin_team_released()): when it is
	dying, its number stays (as a dead entry) while its parent may still
	wait for it; its threads' numbers go; its children's become nobody's to
	wait for. A namespace whose pid 1 this was is zapped.
*/
void
renguin_pidns_team_gone(team_id team, bool dying)
{
	if (atomic_get(&sNamespaceCount) == 0) {
		set_member(team, NULL, NULL);
		return;
	}
	renguin_pidns* zap = NULL;
	if (dying) {
		MutexLocker locker(sLock);
		for (renguin_pidns* ns = sLive; ns != NULL; ns = ns->live_next) {
			remove_entries_locked(ns, &match_thread_of, team);
			for (pid_entry** link = &ns->entries; *link != NULL;) {
				pid_entry* entry = *link;
				bool remove = false;
				if (entry->is_team && entry->host == team) {
					// someone may wait for it: its parent, if alive
					Team* parent = entry->parent > 0
						? Team::Get(entry->parent) : NULL;
					if (parent != NULL) {
						parent->ReleaseReference();
						entry->dead = true;
					} else
						remove = true;
				} else if (entry->is_team && entry->parent == team) {
					// Haiku drops a dead parent's zombies and re-parents
					// its live children to the kernel team
					if (entry->dead)
						remove = true;
					else
						entry->parent = -1;
				}
				if (remove) {
					*link = entry->next;
					ns->count--;
					free(entry);
				} else
					link = &entry->next;
			}
			if (ns->init == team && !ns->init_gone && zap == NULL)
				zap = acquire(ns);
		}
	}
	if (zap != NULL) {
		zap_namespace(zap);
		renguin_pidns_put(zap);
	}
	set_member(team, NULL, NULL);
}


void
renguin_pidns_thread_gone(thread_id thread)
{
	if (atomic_get(&sNamespaceCount) == 0)
		return;
	MutexLocker locker(sLock);
	for (renguin_pidns* ns = sLive; ns != NULL; ns = ns->live_next) {
		pid_entry* entry = find_host_locked(ns, thread);
		if (entry != NULL && !entry->is_team)
			remove_entries_locked(ns, &match_host, thread);
	}
}


//! A wait*() through Renguin returned \a team: its numbers go.
void
renguin_pidns_reaped(team_id team)
{
	if (atomic_get(&sNamespaceCount) == 0 || team <= 0)
		return;
	MutexLocker locker(sLock);
	for (renguin_pidns* ns = sLive; ns != NULL; ns = ns->live_next)
		remove_entries_locked(ns, &match_dead_host, team);
}


// #pragma mark - signals


/*!	Linux's sig_task_ignored() for SIGNAL_UNKILLABLE: a signal sent from
	inside a namespace to its pid 1 is dropped when pid 1 has no handler
	for it; SIGKILL and SIGSTOP are always dropped from inside. From an
	ancestor namespace everything is delivered.
*/
bool
renguin_pidns_init_ignores(team_id target, int linuxSignal)
{
	renguin_pidns* ns = current_ns();
	if (ns == NULL || linuxSignal == 0)
		return false;
	{
		MutexLocker locker(sLock);
		if (ns->init != target)
			return false;
	}
	if (linuxSignal == LX_SIGKILL || linuxSignal == 19)	// SIGSTOP
		return true;
	int haikuSignal = renguin_signal_to_haiku(linuxSignal);
	if (haikuSignal <= 0)
		return true;
	Team* team = Team::Get(target);
	if (team == NULL)
		return false;
	BReference<Team> reference(team, true);
	TeamLocker teamLocker(team);
	return team->SignalActionFor(haikuSignal).sa_handler == SIG_DFL;
}


/*!	kill() with pid 0, -1 or -pgrp inside a namespace: the teams it reaches
	are the namespace's (kill_something_info(): for -1 every team but the
	caller and pid 1; for a group its members in the namespace). ESRCH if
	there were none.
*/
int64
renguin_pidns_kill_many(int32 pid, int haikuSignal, int linuxSignal)
{
	renguin_pidns* ns = current_ns();
	Team* self = thread_get_current_thread()->team;
	team_id group;
	if (pid == 0) {
		TeamLocker teamLocker(self);
		group = self->group_id;
	} else if (pid < -1) {
		group = renguin_pid_host(-pid);
		if (group < 0)
			return -LX_ESRCH;
	} else
		group = -1;

	team_id* teams = NULL;
	int32 count = 0;
	{
		MutexLocker locker(sLock);
		teams = (team_id*)malloc(sizeof(team_id) * (ns->count + 1));
		if (teams == NULL)
			return -LX_ENOMEM;
		for (pid_entry* entry = ns->entries; entry != NULL;
				entry = entry->next) {
			if (!entry->is_team || entry->dead)
				continue;
			if (pid == -1 && (entry->host == self->id
					|| entry->host == ns->init)) {
				continue;
			}
			teams[count++] = entry->host;
		}
	}

	bool found = false;
	status_t lastError = B_BAD_TEAM_ID;
	for (int32 i = 0; i < count; i++) {
		if (group >= 0) {
			Team* team = Team::Get(teams[i]);
			if (team == NULL)
				continue;
			pid_t teamGroup = team->group_id;
			team->ReleaseReference();
			if (teamGroup != group)
				continue;
		}
		if (renguin_pidns_init_ignores(teams[i], linuxSignal)) {
			found = true;
			continue;
		}
		Signal signal(haikuSignal, SI_USER, B_OK, self->id);
		status_t status = send_signal_to_team_id(teams[i], signal,
			B_CHECK_PERMISSION);
		if (status == B_OK)
			found = true;
		else
			lastError = status;
	}
	free(teams);
	if (found)
		return 0;
	if (lastError == B_BAD_TEAM_ID)
		return -LX_ESRCH;
	return renguin_encode(lastError);
}


// #pragma mark - /proc and setns()


/*!	/proc/<pid>/ns/pid (\a forChildren false) or pid_for_children: the
	namespace, with a reference; NULL for the first.
*/
renguin_pidns*
renguin_pidns_acquire_of(team_id team, bool forChildren, bool* _missing)
{
	*_missing = false;
	if (atomic_get(&sNamespaceCount) == 0)
		return NULL;
	MutexLocker locker(sLock);
	pidns_member* member = member_locked(team);
	if (member == NULL)
		return NULL;
	renguin_pidns* ns = forChildren ? member->children : member->ns;
	// pidns_for_children_get(): no pid_for_children link until the
	// namespace has its pid 1
	if (forChildren && ns != NULL && ns->init < 0) {
		*_missing = true;
		return NULL;
	}
	return acquire(ns);
}


uint32
renguin_pidns_inode(const renguin_pidns* ns)
{
	return ns != NULL ? ns->inode : kInitInode;
}


/*!	setns() into \a target (NULL: the first), checked by the caller
	(CAP_SYS_ADMIN over its owner and in the caller's namespace).
	Linux's pidns_install(): only pid_for_children changes, to the caller's
	own namespace or one below it (EINVAL otherwise).
*/
int64
renguin_pidns_join(renguin_pidns* target)
{
	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return -LX_EINVAL;
	renguin_pidns* active = data->pidns;
	int32 activeLevel = active != NULL ? active->level : 0;
	int32 targetLevel = target != NULL ? target->level : 0;
	if (targetLevel < activeLevel)
		return -LX_EINVAL;
	renguin_pidns* ancestor = target;
	while (ancestor != NULL && ancestor->level > activeLevel)
		ancestor = ancestor->parent;
	if (ancestor != active)
		return -LX_EINVAL;
	team_id team = thread_get_current_thread()->team->id;
	if (set_member(team, active, target) != B_OK)
		return -LX_ENOMEM;
	MutexLocker locker(data->lock);
	data->pidns_children = target;
	return 0;
}


renguin_userns*
renguin_pidns_owner(const renguin_pidns* ns)
{
	return ns != NULL ? ns->owner : NULL;
}


/*!	The teams the calling team's namespace holds, as its numbers, for the
	/proc listing: calls \a callback with each live one's host ID and
	number. Without a namespace, returns false (the caller lists all).
*/
bool
renguin_pidns_list(void (*callback)(int32 host, int32 local, void* cookie),
	void* cookie)
{
	renguin_pidns* ns = current_ns();
	if (ns == NULL)
		return false;
	int32* pairs;
	int32 count = 0;
	{
		MutexLocker locker(sLock);
		pairs = (int32*)malloc(sizeof(int32) * 2 * (ns->count + 1));
		if (pairs == NULL)
			return true;
		for (pid_entry* entry = ns->entries; entry != NULL;
				entry = entry->next) {
			if (!entry->is_team || entry->dead)
				continue;
			pairs[count * 2] = entry->host;
			pairs[count * 2 + 1] = entry->local;
			count++;
		}
	}
	for (int32 i = 0; i < count; i++)
		callback(pairs[i * 2], pairs[i * 2 + 1], cookie);
	free(pairs);
	return true;
}


// #pragma mark - process descriptors


/*!	A pidfd's team, as the caller may use it: EBADF if \a fd is not a
	process descriptor; EINVAL if its team is in no namespace the caller
	can see (Linux's access_pidfd_pidns()).
*/
static int64
pidfd_team(int fd, team_id* _team, bool* _exited, int* _openMode)
{
	status_t status = pidfd_get_team(fd, false, _team, _exited, _openMode);
	if (status != B_OK)
		return -LX_EBADF;
	// a team that has exited may have lost its numbers already (it was
	// waited for): the caller's ESRCH or ECHILD then, as on Linux
	renguin_pidns* ns = current_ns();
	if (ns != NULL && !*_exited) {
		MutexLocker locker(sLock);
		if (find_host_locked(ns, *_team) == NULL)
			return -LX_EINVAL;
	}
	return 0;
}


int64
renguin_sys_pidfd_open(int64 pid, uint64 flags)
{
	if ((flags & ~(uint64)LX_O_NONBLOCK) != 0 || pid <= 0)
		return -LX_EINVAL;
	int32 host = renguin_pid_host((int32)pid);
	if (host < 0)
		return -LX_ESRCH;
	Team* team = Team::Get(host);
	if (team == NULL) {
		// a thread that leads no thread group (6.1: EINVAL)
		Thread* thread = Thread::Get(host);
		if (thread == NULL)
			return -LX_ESRCH;
		thread->ReleaseReference();
		return -LX_EINVAL;
	}
	team->ReleaseReference();
	int fd = pidfd_create(host, O_CLOEXEC
		| ((flags & LX_O_NONBLOCK) != 0 ? O_NONBLOCK : 0), false);
	if (fd == B_BAD_TEAM_ID)
		return -LX_ESRCH;
	return fd < 0 ? renguin_encode(fd) : fd;
}


/*!	pidfd_send_signal(): as kill() to the descriptor's team, or as
	rt_sigqueueinfo() with \a info. Linux's rules: flags 0; si_signo must be
	the signal; another team may only be sent a code below 0 other than
	SI_TKILL (EPERM); ESRCH once the team has exited.
*/
int64
renguin_sys_pidfd_send_signal(int fd, int64 signal, uint64 info,
	uint64 flags)
{
	if (flags != 0)
		return -LX_EINVAL;
	if (signal < 0 || signal > LX_NSIG)
		return -LX_EINVAL;
	team_id team;
	bool exited;
	int64 result = pidfd_team(fd, &team, &exited, NULL);
	if (result != 0)
		return result;
	int haikuSignal = 0;
	if (signal != 0) {
		haikuSignal = renguin_signal_to_haiku((int)signal);
		if (haikuSignal == 0)
			return -LX_EINVAL;
	}

	Thread* current = thread_get_current_thread();
	int32 code = SI_USER;
	union sigval value;
	value.sival_ptr = NULL;
	if (info != 0) {
		struct {
			int32	signo;
			int32	errnoValue;
			int32	code;
			int32	pad;
			int32	pid;
			uint32	uid;
			uint64	value;
			uint8	rest[96];
		} linuxInfo;
		static_assert(sizeof(linuxInfo) == 128, "Linux siginfo");
		if (renguin_copy_in(&linuxInfo, info, sizeof(linuxInfo)) != B_OK)
			return -LX_EFAULT;
		if (linuxInfo.signo != signal)
			return -LX_EINVAL;
		if (team != current->team->id
			&& (linuxInfo.code >= 0 || linuxInfo.code == LX_SI_TKILL)) {
			return -LX_EPERM;
		}
		// negative codes travel unchanged (signal.cpp hands them back)
		code = linuxInfo.code < 0 ? linuxInfo.code : SI_USER;
		value.sival_ptr = (void*)(addr_t)linuxInfo.value;
	}
	if (exited)
		return -LX_ESRCH;
	if (renguin_pidns_init_ignores(team, (int)signal))
		return 0;

	Signal haikuInfo(haikuSignal, code, B_OK, current->team->id);
	haikuInfo.SetUserValue(value);
	status_t status = send_signal_to_team_id(team, haikuInfo,
		B_CHECK_PERMISSION | (info != 0 ? SIGNAL_FLAG_QUEUING_REQUIRED : 0));
	if (status == B_BAD_TEAM_ID)
		return -LX_ESRCH;
	return renguin_encode(status);
}


/*!	pidfd_getfd(): a copy of the team's descriptor \a targetFD,
	close-on-exec. Linux checks PTRACE_MODE_ATTACH_REALCREDS; until R7 the
	check is userns.cpp's interim one (renguin_may_read_team(): the same
	user, or CAP_SYS_PTRACE over the team's user namespace; never a native
	team).
*/
int64
renguin_sys_pidfd_getfd(int pidfd, int targetFD, uint64 flags)
{
	if (flags != 0)
		return -LX_EINVAL;
	team_id team;
	bool exited;
	int64 result = pidfd_team(pidfd, &team, &exited, NULL);
	if (result != 0)
		return result;
	if (exited)
		return -LX_ESRCH;
	if (!renguin_may_read_team(team))
		return -LX_EPERM;
	if (targetFD < 0)
		return -LX_EBADF;
	int fd = pidfd_copy_team_fd(team, targetFD, O_CLOEXEC);
	if (fd == B_FILE_ERROR)
		return -LX_EBADF;
	if (fd == B_BAD_TEAM_ID)
		return -LX_ESRCH;
	if (fd == B_NOT_ALLOWED)
		return -LX_EPERM;
	return fd < 0 ? renguin_encode(fd) : fd;
}


/*!	waitid(P_PIDFD): the host ID of the descriptor's team for the wait, and
	whether the descriptor is non-blocking (Linux 5.10: then a child that
	has not changed state is EAGAIN).
*/
int64
renguin_pidfd_wait_target(int fd, team_id* _team, bool* _nonBlocking)
{
	bool exited;
	int openMode;
	int64 result = pidfd_team(fd, _team, &exited, &openMode);
	if (result == -LX_EINVAL)
		return -LX_ECHILD;	// not a child the caller can see
	if (result != 0)
		return result;
	*_nonBlocking = (openMode & O_NONBLOCK) != 0;
	return 0;
}


/*!	CLONE_PIDFD: a process descriptor for the new child, close-on-exec. */
int64
renguin_pidfd_for_child(team_id child)
{
	int fd = pidfd_create(child, O_CLOEXEC, false);
	return fd < 0 ? renguin_encode(fd) : fd;
}
