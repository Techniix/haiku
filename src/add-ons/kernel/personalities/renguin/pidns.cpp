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
static const int32 kMaxEntries = 32768;
	// numbers per namespace, threads included (review fix round 2: back to
	// Linux's pid_max default; the tables are hashed)
static const int32 kHashSize = 512;			// buckets per namespace and key
static const int32 kRecordHashSize = 512;	// team records and members
static const team_id kInitReserved = -2;	// pid 1's fork is under way
static const uint32 kInitInode = 0xeffffffc;	// PROC_PID_INIT_INO
static const uint32 kFirstInode = 0xe0000000;	// below the mount
static const uint32 kLastInode = 0xe7ffffff;	// namespaces' range


struct team_record;

/*!	One number in one namespace. A team's entry (\a is_team) lives from its
	fork until it has been waited for; a thread's from its creation until it
	exits (review fix round 2: numbered when made, so that a full table is
	the creation's EAGAIN, never a TID of 0).

	Review fix round 2: each namespace hashes its entries by host ID and by
	number; every entry is also on its team's record (team_record: the
	team's own entries at every level and its threads'), and a team's entry
	on its parent's record's children, so that a thread's exit, a team's
	death and a wait cost nothing in the size of the tables.
*/
struct pid_entry {
	pid_entry*	host_next;	// the namespace's host hash
	pid_entry*	local_next;	// the namespace's number hash
	pid_entry*	record_next;	// team_record::entries
	pid_entry*	record_previous;
	pid_entry*	child_next;		// the parent's team_record::children
	pid_entry*	child_previous;
	struct renguin_pidns* ns;
	int32		host;		// Haiku's team or thread ID
	int32		local;		// the number in this namespace
	team_id		team;		// the team \a host is, or belongs to
	team_id		parent;		// teams: who waits for it (-1: nobody)
	bool		is_team;
	bool		dead;		// teams: exited, not waited for yet
	bool		reserved;	// R4 review: a fork's number, its team not made
							// yet (renguin_pidns_fork_check())
	bool		linked;		// on the host hash and the records
};

struct team_record {
	team_record*	hash_next;
	team_id			team;
	pid_entry*		entries;	// the team's own and its threads'
	pid_entry*		children;	// its children's team entries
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
	pid_entry*		host_table[kHashSize];
	pid_entry*		local_table[kHashSize];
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
	pidns_member*	next;		// sMembers' bucket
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
static pidns_member* sMembers[kRecordHashSize];		// by team ID
static team_record* sRecords[kRecordHashSize];		// by team ID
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


static void remove_entry_locked(pid_entry* entry);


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
		{
			MutexLocker locker(sLock);
			for (int32 i = 0; i < kHashSize; i++) {
				while (ns->local_table[i] != NULL)
					remove_entry_locked(ns->local_table[i]);
			}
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


static inline uint32
bucket_of(int32 key, int32 size)
{
	return ((uint32)key * 2654435761u) % (uint32)size;
}


/*!	\a team's record; with \a create a new one, taken from \a spare when
	given (renguin_pidns_fork_check() sets records aside so that the fork
	hook does not allocate).
*/
static team_record*
record_of(team_id team, bool create, team_record** spare = NULL)
{
	team_record** link = &sRecords[bucket_of(team, kRecordHashSize)];
	for (team_record* record = *link; record != NULL;
			record = record->hash_next) {
		if (record->team == team)
			return record;
	}
	if (!create)
		return NULL;
	team_record* record;
	if (spare != NULL && *spare != NULL) {
		record = *spare;
		*spare = NULL;
		memset(record, 0, sizeof(*record));
	} else
		record = (team_record*)calloc(1, sizeof(team_record));
	if (record == NULL)
		return NULL;
	record->team = team;
	record->hash_next = *link;
	*link = record;
	return record;
}


static void
record_drop_if_empty(team_record* record)
{
	if (record == NULL || record->entries != NULL || record->children != NULL)
		return;
	for (team_record** link = &sRecords[bucket_of(record->team,
			kRecordHashSize)]; *link != NULL; link = &(*link)->hash_next) {
		if (*link == record) {
			*link = record->hash_next;
			free(record);
			return;
		}
	}
}


static pid_entry*
find_host_locked(renguin_pidns* ns, int32 host)
{
	for (pid_entry* entry = ns->host_table[bucket_of(host, kHashSize)];
			entry != NULL; entry = entry->host_next) {
		if (entry->host == host)
			return entry;
	}
	return NULL;
}


static pid_entry*
find_local_locked(renguin_pidns* ns, int32 local)
{
	for (pid_entry* entry = ns->local_table[bucket_of(local, kHashSize)];
			entry != NULL; entry = entry->local_next) {
		if (entry->local == local)
			return entry;
	}
	return NULL;
}


static void
unlink_child(pid_entry* entry)
{
	team_record* parent = entry->parent > 0
		? record_of(entry->parent, false) : NULL;
	if (parent == NULL)
		return;
	if (entry->child_previous != NULL)
		entry->child_previous->child_next = entry->child_next;
	else if (parent->children == entry)
		parent->children = entry->child_next;
	else
		return;		// not on the list
	if (entry->child_next != NULL)
		entry->child_next->child_previous = entry->child_previous;
	entry->child_next = entry->child_previous = NULL;
	record_drop_if_empty(parent);
}


/*!	Puts a numbered entry (its host, team and parent set) on the host hash,
	its team's record and its parent's children. false: no memory for a
	record (the entry stays unlinked).
*/
static bool
link_entry_locked(pid_entry* entry, team_record** spares = NULL)
{
	team_record* record = record_of(entry->team, true,
		spares != NULL ? &spares[0] : NULL);
	team_record* parent = entry->is_team && entry->parent > 0
		? record_of(entry->parent, true, spares != NULL ? &spares[1] : NULL)
		: NULL;
	if (record == NULL || (entry->is_team && entry->parent > 0
			&& parent == NULL)) {
		record_drop_if_empty(record);
		return false;
	}
	renguin_pidns* ns = entry->ns;
	pid_entry** bucket = &ns->host_table[bucket_of(entry->host, kHashSize)];
	entry->host_next = *bucket;
	*bucket = entry;
	entry->record_previous = NULL;
	entry->record_next = record->entries;
	if (record->entries != NULL)
		record->entries->record_previous = entry;
	record->entries = entry;
	if (parent != NULL) {
		entry->child_previous = NULL;
		entry->child_next = parent->children;
		if (parent->children != NULL)
			parent->children->child_previous = entry;
		parent->children = entry;
	}
	entry->linked = true;
	return true;
}


//! Takes an entry off every list and frees it
static void
remove_entry_locked(pid_entry* entry)
{
	renguin_pidns* ns = entry->ns;
	for (pid_entry** link = &ns->local_table[bucket_of(entry->local,
			kHashSize)]; *link != NULL; link = &(*link)->local_next) {
		if (*link == entry) {
			*link = entry->local_next;
			break;
		}
	}
	if (entry->linked) {
		for (pid_entry** link = &ns->host_table[bucket_of(entry->host,
				kHashSize)]; *link != NULL; link = &(*link)->host_next) {
			if (*link == entry) {
				*link = entry->host_next;
				break;
			}
		}
		team_record* record = record_of(entry->team, false);
		if (entry->record_previous != NULL)
			entry->record_previous->record_next = entry->record_next;
		else if (record != NULL)
			record->entries = entry->record_next;
		if (entry->record_next != NULL)
			entry->record_next->record_previous = entry->record_previous;
		if (entry->is_team && entry->parent > 0)
			unlink_child(entry);
		record_drop_if_empty(record);
	}
	ns->count--;
	free(entry);
}


/*!	Linux's alloc_pid() for one level: the next free number, cyclic. The
	entry is on the number hash; with \a host > 0 also linked
	(link_entry_locked()). NULL when the level is full or out of memory.
*/
static pid_entry*
add_entry_locked(renguin_pidns* ns, int32 host, team_id team, team_id parent,
	bool isTeam)
{
	if (ns->count >= kMaxEntries)
		return NULL;
	pid_entry* entry = (pid_entry*)calloc(1, sizeof(pid_entry));
	if (entry == NULL)
		return NULL;
	int32 local;
	do {
		local = ns->next_local;
		ns->next_local = local >= kPidMax - 1 ? 2 : local + 1;
	} while (find_local_locked(ns, local) != NULL);
	entry->ns = ns;
	entry->host = host;
	entry->local = local;
	entry->team = team;
	entry->parent = parent;
	entry->is_team = isTeam;
	pid_entry** bucket = &ns->local_table[bucket_of(local, kHashSize)];
	entry->local_next = *bucket;
	*bucket = entry;
	ns->count++;
	if (host > 0 && !link_entry_locked(entry)) {
		remove_entry_locked(entry);
		return NULL;
	}
	return entry;
}


//! Every entry of \a ns, for the few calls that list or kill them all
#define FOR_EACH_ENTRY(ns, entry) \
	for (int32 bucket_ = 0; bucket_ < kHashSize; bucket_++) \
		for (pid_entry* entry = (ns)->local_table[bucket_]; entry != NULL; \
				entry = entry->local_next)


// #pragma mark - membership


static pidns_member*
member_locked(team_id team)
{
	for (pidns_member* member = sMembers[bucket_of(team, kRecordHashSize)];
			member != NULL; member = member->next) {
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
		for (pidns_member** link = &sMembers[bucket_of(team,
				kRecordHashSize)]; *link != NULL; link = &(*link)->next) {
			if ((*link)->team == team) {
				old = *link;
				*link = old->next;
				break;
			}
		}
		if (fresh != NULL) {
			fresh->next = sMembers[bucket_of(team, kRecordHashSize)];
			sMembers[bucket_of(team, kRecordHashSize)] = fresh;
		}
	}
	if (old != NULL) {
		renguin_pidns_put(old->ns);
		renguin_pidns_put(old->children);
		free(old);
	}
	return B_OK;
}


/*!	R4 review, finding 1: the calling team's pid_for_children becomes
	\a children, if it is \a expected now (else false), in the membership
	and in the team's data together, under sLock, which every reader of
	pid_for_children holds; the old reference is put after the swap.
*/
static status_t
swap_children(renguin_team* data, team_id team, renguin_pidns* expected,
	renguin_pidns* children, bool* _swapped)
{
	*_swapped = false;
	pidns_member* fresh = (pidns_member*)malloc(sizeof(pidns_member));
	if (fresh == NULL)
		return B_NO_MEMORY;
	renguin_pidns* old = NULL;
	{
		MutexLocker locker(sLock);
		if (data->pidns_children != expected)
			return free(fresh), B_OK;
		pidns_member* member = member_locked(team);
		if (member == NULL) {
			member = fresh;
			fresh = NULL;
			member->team = team;
			member->ns = acquire(data->pidns);
			member->children = NULL;
			member->next = sMembers[bucket_of(team, kRecordHashSize)];
			sMembers[bucket_of(team, kRecordHashSize)] = member;
		}
		old = member->children;
		member->children = acquire(children);
		data->pidns_children = children;
		*_swapped = true;
	}
	free(fresh);
	renguin_pidns_put(old);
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


//! unshare(CLONE_NEWPID) is EINVAL once pid_for_children is another
bool
renguin_pidns_children_own()
{
	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return true;
	MutexLocker locker(sLock);
	return data->pidns_children == data->pidns;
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
		return entry->reserved ? 0 : entry->local;
	// A thread that has no number: since review fix round 2 threads are
	// numbered when made (renguin_pidns_thread_created()) and teams enter a
	// PID namespace only by fork, single-threaded, so this should not
	// happen; it is logged, and the thread numbered now if there is room.
	Thread* thread = Thread::Get(host);
	if (thread == NULL)
		return 0;
	team_id team = thread->team->id;
	thread->ReleaseReference();
	pid_entry* teamEntry = find_host_locked(ns, team);
	if (teamEntry == NULL || teamEntry->dead)
		return 0;
	static int32 sLogged = 0;
	if (atomic_add(&sLogged, 1) < 8) {
		dprintf("renguin: pidns: thread %" B_PRId32 " of team %" B_PRId32
			" had no number; numbered late\n", host, team);
	}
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
	return entry != NULL && !entry->reserved ? entry->host : -1;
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
	renguin_pidns* parent;
	{
		MutexLocker locker(sLock);
		if (data->pidns_children != data->pidns)
			return -LX_EINVAL;
		parent = acquire(data->pidns);
	}
	int64 result = -LX_EPERM;
	if (renguin_userns_capable(LX_CAP_SYS_ADMIN, owner))
		result = create_ns(parent, owner, _ns);
	renguin_pidns_put(parent);
	return result;
}


/*!	unshare(CLONE_NEWPID): the caller's later children are made in a new
	namespace below its own, whose first child is pid 1. EINVAL if its
	pid_for_children is already another (also when another thread of the
	team made one in between).
*/
int64
renguin_pidns_unshare()
{
	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return -LX_EINVAL;
	{
		MutexLocker locker(sLock);
		if (data->pidns_children != data->pidns)
			return -LX_EINVAL;
	}
	if (!renguin_userns_capable(LX_CAP_SYS_ADMIN, data->userns))
		return -LX_EPERM;
	renguin_pidns* ns;
	int64 result = create_ns(data->pidns, data->userns, &ns);
	if (result != 0)
		return result;
	bool swapped;
	status_t status = swap_children(data,
		thread_get_current_thread()->team->id, data->pidns, ns, &swapped);
	renguin_pidns_put(ns);
	if (status != B_OK)
		return -LX_ENOMEM;
	return swapped ? 0 : -LX_EINVAL;
}


//! Gives back what renguin_pidns_fork_check() set aside and the hook did
//! not take (the fork failed before it)
void
renguin_pidns_release(renguin_pid_reservation* reservation)
{
	if (reservation == NULL)
		return;
	free(reservation->records[0]);
	free(reservation->records[1]);
	reservation->records[0] = reservation->records[1] = NULL;
	if (reservation->ns == NULL)
		return;
	{
		MutexLocker locker(sLock);
		renguin_pidns* level = reservation->ns;
		for (int32 i = 0; i < reservation->levels && level != NULL;
				i++, level = level->parent) {
			pid_entry* entry = reservation->entries[i];
			if (entry == NULL)
				continue;
			remove_entry_locked(entry);
			reservation->entries[i] = NULL;
		}
		// Linux's PIDNS_ADDING stays: the next fork may be pid 1 again
		if (reservation->is_init && reservation->ns->init == kInitReserved)
			reservation->ns->init = -1;
	}
	free(reservation->member);
	reservation->member = NULL;
	renguin_pidns_put(reservation->ns);
	reservation->ns = NULL;
}


/*!	Before a fork (in the parent), R4 review findings 4 and 11: the child
	will be made in \a newNS (clone(CLONE_NEWPID)) or the caller's
	pid_for_children. Refused with ENOMEM if pid 1 of that namespace, or of
	any above it, has exited (Linux's alloc_pid() without PIDNS_ADDING),
	EAGAIN if a level is full, EINTR if the caller is being killed (a fatal
	signal pending: Linux's copy_process()). Otherwise a number is set
	aside at every level, and the membership entry, so that the fork hook
	only fills them in; renguin_pidns_release() gives back what it did not
	take.
*/
int64
renguin_pidns_fork_check(renguin_pidns* newNS,
	renguin_pid_reservation* reservation)
{
	memset(reservation, 0, sizeof(*reservation));
	if (newNS == NULL && atomic_get(&sNamespaceCount) == 0)
		return 0;
	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return 0;
	Thread* thread = thread_get_current_thread();
	if ((thread->AllPendingSignals() & SIGNAL_TO_MASK(SIGKILL)) != 0)
		return -LX_EINTR;

	pidns_member* member = (pidns_member*)malloc(sizeof(pidns_member));
	team_record* records[2] = {
		(team_record*)malloc(sizeof(team_record)),
		(team_record*)malloc(sizeof(team_record))
	};
	if (member == NULL || records[0] == NULL || records[1] == NULL) {
		free(member);
		free(records[0]);
		free(records[1]);
		return -LX_ENOMEM;
	}
	reservation->records[0] = records[0];
	reservation->records[1] = records[1];
	MutexLocker locker(sLock);
	renguin_pidns* ns = newNS != NULL ? newNS : data->pidns_children;
	if (ns == NULL) {
		locker.Unlock();
		free(member);
		free(records[0]);
		free(records[1]);
		memset(reservation, 0, sizeof(*reservation));
		return 0;
	}
	int32 levels = 0;
	for (renguin_pidns* level = ns; level != NULL; level = level->parent) {
		if (level->init_gone) {
			locker.Unlock();
			free(member);
			free(records[0]);
			free(records[1]);
			memset(reservation, 0, sizeof(*reservation));
			return -LX_ENOMEM;
		}
		if (level->count >= kMaxEntries) {
			locker.Unlock();
			free(member);
			free(records[0]);
			free(records[1]);
			memset(reservation, 0, sizeof(*reservation));
			return -LX_EAGAIN;
		}
		levels++;
	}
	reservation->ns = acquire(ns);
	reservation->member = member;
	reservation->levels = levels;
	if (ns->init == -1 && !ns->init_gone) {
		ns->init = kInitReserved;
		reservation->is_init = true;
		// pid 1 is numbered 1, whatever was handed out before
		if (find_local_locked(ns, 1) == NULL)
			ns->next_local = 1;
	}
	int32 i = 0;
	for (renguin_pidns* level = ns; level != NULL; level = level->parent) {
		pid_entry* entry = add_entry_locked(level, 0, 0, -1, true);
		if (entry == NULL) {
			locker.Unlock();
			renguin_pidns_release(reservation);
			return -LX_ENOMEM;
		}
		entry->reserved = true;
		reservation->entries[i++] = entry;
	}
	return 0;
}


/*!	Fork hook (in the parent, before the child runs): the child takes what
	renguin_pidns_fork_check() set aside: its numbers, its membership, and
	pid 1 if it is the namespace's first team. Never fails (finding 11).
*/
void
renguin_pidns_forked(Team* parent, Team* child, renguin_team* childData,
	renguin_pid_reservation* reservation)
{
	childData->pidns = NULL;
	childData->pidns_children = NULL;
	childData->ns_pid = child->id;
	if (reservation == NULL || reservation->ns == NULL)
		return;

	renguin_pidns* ns = reservation->ns;
	MutexLocker locker(sLock);
	for (int32 i = 0; i < reservation->levels; i++) {
		pid_entry* entry = reservation->entries[i];
		entry->host = child->id;
		entry->team = child->id;
		entry->parent = parent->id;
		entry->reserved = false;
		if (!link_entry_locked(entry, reservation->records)) {
			// no memory for a team record: the number goes (the child is
			// then not found in this namespace; never seen in practice)
			remove_entry_locked(entry);
		}
		reservation->entries[i] = NULL;
	}
	if (reservation->is_init)
		ns->init = child->id;
	pidns_member* member = reservation->member;
	reservation->member = NULL;
	member->team = child->id;
	member->ns = acquire(ns);
	member->children = acquire(ns);
	member->next = sMembers[bucket_of(child->id, kRecordHashSize)];
	sMembers[bucket_of(child->id, kRecordHashSize)] = member;
	childData->pidns = ns;
	childData->pidns_children = ns;
	pid_entry* own = find_host_locked(ns, child->id);
	childData->ns_pid = own != NULL ? own->local : child->id;
	// a team in a PID namespace is confined (rule 2.5): it cannot exec a
	// native program, which would leave the namespace's bookkeeping
	childData->initial_confinement.namespaced = true;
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
	the team table, which the fork hook runs before). A child made while
	pid 1 of its namespace or of one above was dying (finding 4) ends as
	the namespace's other teams did.
*/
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
		bool doomed = false;
		for (renguin_pidns* level = member->ns; level != NULL;
				level = level->parent) {
			doomed |= level->init_gone;
		}
		if (doomed) {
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
			FOR_EACH_ENTRY(ns, entry) {
				if (entry->is_team && !entry->dead && !entry->reserved
					&& entry->host != ns->init) {
					teams[count++] = entry->host;
				}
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


/*!	Whether a parent will wait for its dead child through Renguin (R4
	review, finding 2): not when it is gone, native (its wait never comes
	here), or ignores SIGCHLD (SIG_IGN or SA_NOCLDWAIT: Haiku reaps the
	child itself).

	Lock order (review fix round 2): it locks the parent's team and nothing
	else. Its only caller, renguin_pidns_team_gone(), runs from the dying
	team's ~Team (foreign_personality_team_released()), where no team lock
	and not sLock are held, and calls it between its two sLock sections, so
	no other team's lock (nor sLock) is ever held while the parent's is
	taken.
*/
static bool
parent_will_wait(team_id parentID)
{
	if (parentID <= 0)
		return false;
	Team* parent = Team::Get(parentID);
	if (parent == NULL)
		return false;
	BReference<Team> reference(parent, true);
	if (!renguin_is_linux_team(parent))
		return false;
	TeamLocker teamLocker(parent);
	const struct sigaction& action = parent->SignalActionFor(SIGCHLD);
	return action.sa_handler != SIG_IGN
		&& (action.sa_flags & SA_NOCLDWAIT) == 0;
}


void
renguin_pidns_team_gone(team_id team, bool dying, bool neverStarted)
{
	if (atomic_get(&sNamespaceCount) == 0) {
		set_member(team, NULL, NULL);
		return;
	}
	renguin_pidns* zap = NULL;
	if (dying) {
		team_id parent = -1;
		{
			MutexLocker locker(sLock);
			team_record* record = record_of(team, false);
			for (pid_entry* entry = record != NULL ? record->entries : NULL;
					entry != NULL; entry = entry->record_next) {
				if (entry->is_team && entry->host == team) {
					parent = entry->parent;
					break;
				}
			}
		}
		// no lock held here (parent_will_wait() locks the parent)
		bool waited = !neverStarted && parent_will_wait(parent);

		MutexLocker locker(sLock);
		team_record* record = record_of(team, false);
		if (record != NULL) {
			// the team's own numbers, and its threads' (review fix round 2:
			// from its record, not a walk of every table)
			pid_entry* entry = record->entries;
			while (entry != NULL) {
				pid_entry* next = entry->record_next;
				bool last = next == NULL && record->children == NULL;
				if (entry->is_team && entry->host == team) {
					if (waited)
						entry->dead = true;
					else {
						remove_entry_locked(entry);
						if (last)
							break;
					}
				} else {
					remove_entry_locked(entry);
					if (last)
						break;
				}
				entry = next;
			}
			// its children: Haiku drops a dead parent's zombies and
			// re-parents its live children to the kernel team
			record = record_of(team, false);
			while (record != NULL && record->children != NULL) {
				pid_entry* child = record->children;
				if (child->dead) {
					remove_entry_locked(child);
				} else {
					unlink_child(child);
					child->parent = -1;
				}
				record = record_of(team, false);
			}
		}
		for (renguin_pidns* ns = sLive; ns != NULL; ns = ns->live_next) {
			if (ns->init != team)
				continue;
			if (neverStarted) {
				// its fork failed after the hook: the namespace is ready
				// for a pid 1 again (Linux's PIDNS_ADDING)
				ns->init = -1;
				ns->next_local = 1;
			} else if (!ns->init_gone && zap == NULL)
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
renguin_pidns_thread_gone(team_id team, thread_id thread)
{
	if (atomic_get(&sNamespaceCount) == 0)
		return;
	MutexLocker locker(sLock);
	// its team's record holds its numbers at every level (PR A final
	// review: no walk of every namespace)
	team_record* record = record_of(team, false);
	pid_entry* entry = record != NULL ? record->entries : NULL;
	while (entry != NULL) {
		pid_entry* next = entry->record_next;
		if (!entry->is_team && entry->host == thread) {
			bool last = next == NULL && record->children == NULL
				&& record->entries == entry && entry->record_next == NULL;
			remove_entry_locked(entry);
			if (last || record_of(team, false) == NULL)
				break;
		}
		entry = next;
	}
}


void
renguin_pidns_reaped(team_id team)
{
	if (atomic_get(&sNamespaceCount) == 0 || team <= 0)
		return;
	MutexLocker locker(sLock);
	team_record* record = record_of(team, false);
	if (record == NULL)
		return;
	for (pid_entry* entry = record->entries; entry != NULL;) {
		pid_entry* next = entry->record_next;
		if (entry->is_team && entry->dead && entry->host == team) {
			// the record goes with its last entry: look it up again
			bool last = next == NULL;
			remove_entry_locked(entry);
			if (last || record_of(team, false) == NULL)
				break;
		}
		entry = next;
	}
}


/*!	Review fix round 2: a new thread of \a team gets its number in the
	team's namespace and every one above when it is made; a full level is
	EAGAIN (the thread is not made), never a TID of 0.
*/
status_t
renguin_pidns_thread_created(team_id team, thread_id thread)
{
	if (atomic_get(&sNamespaceCount) == 0)
		return B_OK;
	MutexLocker locker(sLock);
	pidns_member* member = member_locked(team);
	if (member == NULL || member->ns == NULL)
		return B_OK;
	for (renguin_pidns* level = member->ns; level != NULL;
			level = level->parent) {
		if (level->count >= kMaxEntries)
			return B_WOULD_BLOCK;
	}
	for (renguin_pidns* level = member->ns; level != NULL;
			level = level->parent) {
		if (add_entry_locked(level, thread, team, -1, false) == NULL) {
			for (renguin_pidns* undo = member->ns; undo != level;
					undo = undo->parent) {
				pid_entry* entry = find_host_locked(undo, thread);
				if (entry != NULL)
					remove_entry_locked(entry);
			}
			return B_NO_MEMORY;
		}
	}
	return B_OK;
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


/*!	R4 review, finding 10 (security model sections 6.2 and 7): a confined
	team (seccomp, no_new_privs or a namespace) may not signal a native
	team: EPERM. And pid 1's protection (renguin_pidns_init_ignores()).
	Returns 0 to send, 1 to drop the signal quietly, or a negative errno.
*/
int64
renguin_signal_target_check(team_id target, int linuxSignal)
{
	if (renguin_confined(renguin_current_confinement())) {
		Team* team = Team::Get(target);
		if (team != NULL) {
			bool native = !renguin_is_linux_team(team);
			team->ReleaseReference();
			if (native)
				return -LX_EPERM;
		}
	}
	return renguin_pidns_init_ignores(target, linuxSignal) ? 1 : 0;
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
		FOR_EACH_ENTRY(ns, entry) {
			if (!entry->is_team || entry->dead || entry->reserved)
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
		int64 check = renguin_signal_target_check(teams[i], linuxSignal);
		if (check == 1) {
			found = true;
			continue;
		}
		if (check < 0) {
			lastError = EPERM;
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
	// the caller is single-threaded (userns.cpp); the swap is under sLock
	// for the readers all the same (finding 1)
	renguin_pidns* current;
	{
		MutexLocker locker(sLock);
		current = data->pidns_children;
	}
	bool swapped;
	if (swap_children(data, thread_get_current_thread()->team->id, current,
			target, &swapped) != B_OK) {
		return -LX_ENOMEM;
	}
	return swapped ? 0 : -LX_EINVAL;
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
		FOR_EACH_ENTRY(ns, entry) {
			if (!entry->is_team || entry->dead || entry->reserved)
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
	// a thread that leads no thread group is EINVAL (6.1); a zombie child
	// gives an exited descriptor (finding 6)
	int fd = pidfd_open_team(host, O_CLOEXEC
		| ((flags & LX_O_NONBLOCK) != 0 ? O_NONBLOCK : 0));
	if (fd == B_BAD_VALUE)
		return -LX_EINVAL;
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
	if (result == -LX_EBADF) {
		// batch 20: a /proc/<pid> directory FD names its process too; one
		// whose process has ended is ESRCH, as on Linux
		status_t status = renguin_proc_dir_fd_team(fd, &team);
		if (status == B_BAD_TEAM_ID)
			return -LX_ESRCH;
		if (status == B_OK) {
			exited = false;
			result = 0;
		}
	}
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
	int64 check = renguin_signal_target_check(team, (int)signal);
	if (check != 0)
		return check == 1 ? 0 : check;

	Signal haikuInfo(haikuSignal, code, B_OK, current->team->id);
	haikuInfo.SetUserValue(value);
	status_t status = send_signal_to_team_id(team, haikuInfo,
		B_CHECK_PERMISSION | (info != 0 ? SIGNAL_FLAG_QUEUING_REQUIRED : 0));
	if (status == B_BAD_TEAM_ID)
		return -LX_ESRCH;
	return renguin_encode(status);
}


static bool
may_still_attach(Team* team, void* cookie)
{
	return renguin_ptrace_may_access(team->id, RENGUIN_PTRACE_MODE_ATTACH
		| RENGUIN_PTRACE_MODE_REALCREDS) == 0;
}


/*!	pidfd_getfd(): a copy of the team's descriptor \a targetFD,
	close-on-exec. Linux checks PTRACE_MODE_ATTACH_REALCREDS: R7's one
	check (ptrace.cpp, renguin_ptrace_may_access(), Yama's ptrace_scope
	included), before the descriptor is taken and again after.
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
	int64 allowed = renguin_ptrace_may_access(team,
		RENGUIN_PTRACE_MODE_ATTACH | RENGUIN_PTRACE_MODE_REALCREDS);
	if (allowed != 0)
		return allowed == -LX_ESRCH ? -LX_ESRCH : -LX_EPERM;
	if (targetFD < 0)
		return -LX_EBADF;
	// the check again with the descriptor taken (finding 5): a team that
	// changed its credentials or executed a native program in between
	int fd = pidfd_copy_team_fd(team, targetFD, O_CLOEXEC, &may_still_attach,
		NULL);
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
	// the child may have exited already (finding 6): an exited descriptor
	int fd = pidfd_create(child, O_CLOEXEC, false, true);
	return fd < 0 ? renguin_encode(fd) : fd;
}
