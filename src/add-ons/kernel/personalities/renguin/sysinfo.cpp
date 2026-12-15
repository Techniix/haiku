/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * Identity changes, resource usage, scheduling and the small calls around
 * them: set*id, getgroups/setgroups, sysinfo, times, getrusage,
 * get/setpriority, sched_*, personality and the mlock family.
 *
 * FreeBSD counterparts: sys/compat/linux/linux_uid16.c (the 32-bit calls
 * are native there), linux_misc.c (sysinfo, times, getrusage, personality,
 * sched_*). Haiku's user and group calls are libroot wrappers around
 * _kern_setresuid()/_kern_setresgid() (src/system/libroot/posix/unistd/
 * usergroup.cpp); the same mapping is used here.
 */


#include "renguin.h"

#include <algorithm>
#include "linux_defs.h"

#include <stdlib.h>
#include <string.h>

#include <KernelExport.h>
#include <OS.h>

#include <kernel.h>
#include <smp.h>
#include <team.h>
#include <thread.h>
#include <usergroup.h>
#include <AutoDeleter.h>
#include <util/AutoLock.h>
#include <util/ThreadAutoLock.h>


// #pragma mark - users and groups


/*!	The three IDs of a set*id() call to host IDs: -1 stays -1 (no change);
	R2: an ID the team's user namespace does not map fails (EINVAL, as
	Linux's make_kuid() check).
*/
static bool
host_ids(bool group, uint64 first, uint64 second, uint64 third,
	uint32 host[3])
{
	const uint32 ids[3] = { (uint32)first, (uint32)second, (uint32)third };
	for (int i = 0; i < 3; i++) {
		if (ids[i] == (uint32)-1)
			host[i] = (uint32)-1;
		else if (!(group ? renguin_host_gid(ids[i], &host[i])
				: renguin_host_uid(ids[i], &host[i]))) {
			return false;
		}
	}
	return true;
}


static inline bool
in_namespace()
{
	renguin_team* data = renguin_current_team();
	return data != NULL && data->userns != NULL;
}


/*!	R2: Linux's privilege rule inside a user namespace other than the
	first, where the capability is the namespace's (CAP_SETUID 7,
	CAP_SETGID 6): without it, every ID given must be one of the current
	real, effective and saved IDs; setuid() then changes only the effective
	ID, and only to the real or saved one. Haiku's own rule (host uid 0 may
	do anything) still applies on top.
*/
static int64
set_ids(bool group, uint64 first, uint64 second, uint64 third, bool setAll)
{
	uint32 host[3];
	if (!host_ids(group, first, second, third, host))
		return -LX_EINVAL;
	if (setAll && host[0] == (uint32)-1 && in_namespace())
		return -LX_EINVAL;		// setuid(-1): no such ID
	if (!in_namespace()) {
		// batch 11: the ids a program sees (1000 for Renga's uid 0) back to
		// Haiku's; a program that dropped to "its own" uid became uid 1000
		// for real and lost access to everything (apk: "Unable to open
		// log")
		return renguin_encode(group
			? _user_setresgid(host[0], host[1], host[2], setAll)
			: _user_setresuid(host[0], host[1], host[2], setAll));
	}

	Team* team = thread_get_current_thread()->team;
	uint32 old[3];
	{
		TeamLocker teamLocker(team);
		old[0] = group ? team->real_gid : team->real_uid;
		old[1] = group ? team->effective_gid : team->effective_uid;
		old[2] = group ? team->saved_set_gid : team->saved_set_uid;
	}
	const bool privileged = renguin_capable(group ? 6 : 7);
	if (setAll) {
		if (privileged)
			host[1] = host[2] = host[0];
		else if (host[0] == old[0] || host[0] == old[2]) {
			host[1] = host[0];
			host[0] = host[2] = (uint32)-1;
		} else
			return -LX_EPERM;
	} else if (!privileged) {
		for (int i = 0; i < 3; i++) {
			if (host[i] != (uint32)-1 && host[i] != old[0]
				&& host[i] != old[1] && host[i] != old[2]) {
				return -LX_EPERM;
			}
		}
	}
	status_t status = group
		? _user_setresgid(host[0], host[1], host[2], false)
		: _user_setresuid(host[0], host[1], host[2], false);
	if (status != B_OK)
		return renguin_encode(status);
	if (!group) {
		renguin_setuid_capabilities(renguin_linux_id(old[0]),
			renguin_linux_id(old[1]), renguin_linux_id(old[2]));
	}
	return 0;
}


/*!	PR #103 review (finding 6): Linux's commit_creds(): a team whose user
	or group IDs changed is not dumpable any more (only CAP_SYS_PTRACE may
	trace it or read its /proc files), so that a daemon that dropped root
	keeps what it had as root from its new uid's other processes.
*/
static int64
set_ids_and_dumpable(bool group, uint64 first, uint64 second, uint64 third,
	bool setAll)
{
	Team* team = thread_get_current_thread()->team;
	uint32 before[3];
	{
		TeamLocker teamLocker(team);
		before[0] = group ? team->real_gid : team->real_uid;
		before[1] = group ? team->effective_gid : team->effective_uid;
		before[2] = group ? team->saved_set_gid : team->saved_set_uid;
	}
	// not dumpable before the IDs change (another team's check never sees
	// the new IDs with the old flag); put back if nothing changed
	renguin_team* data = renguin_current_team();
	bool wasNotDumpable = data != NULL
		&& __atomic_load_n(&data->not_dumpable, __ATOMIC_ACQUIRE);
	if (data != NULL)
		__atomic_store_n(&data->not_dumpable, true, __ATOMIC_RELEASE);
	int64 result = set_ids(group, first, second, third, setAll);
	if (result != 0) {
		if (data != NULL) {
			__atomic_store_n(&data->not_dumpable, wasNotDumpable,
				__ATOMIC_RELEASE);
		}
		return result;
	}
	bool changed;
	{
		TeamLocker teamLocker(team);
		changed = before[0] != (group ? team->real_gid : team->real_uid)
			|| before[1] != (group ? team->effective_gid
				: team->effective_uid)
			|| before[2] != (group ? team->saved_set_gid
				: team->saved_set_uid);
	}
	if (!changed && data != NULL)
		__atomic_store_n(&data->not_dumpable, wasNotDumpable, __ATOMIC_RELEASE);
	return 0;
}


int64
renguin_sys_setresuid(uint64 ruid, uint64 euid, uint64 suid, bool setAll)
{
	return set_ids_and_dumpable(false, ruid, euid, suid, setAll);
}


int64
renguin_sys_setresgid(uint64 rgid, uint64 egid, uint64 sgid, bool setAll)
{
	return set_ids_and_dumpable(true, rgid, egid, sgid, setAll);
}


/*!	setfsuid()/setfsgid(): Haiku has no separate file system IDs (they
	always follow the effective IDs, as Linux's do unless changed). The
	call returns the current value and changes nothing; Linux's callers
	check by calling again, and see that the change did not take.
*/
int64
renguin_sys_setfsuid(uint64 uid)
{
	return renguin_linux_id(thread_get_current_thread()->team->effective_uid);
}


int64
renguin_sys_setfsgid(uint64 gid)
{
	return renguin_linux_gid(thread_get_current_thread()->team->effective_gid);
}


/*!	R2: inside a user namespace other than the first, the groups as its
	gid_map shows them (unmapped ones as 65534).
*/
int64
renguin_sys_getgroups(int64 count, uint64 list)
{
	if ((int32)count < 0)
		return -LX_EINVAL;
	// gid_t is 32 bits on both systems.
	ssize_t result = _user_getgroups((int32)count, (gid_t*)(addr_t)list);
	if (result <= 0 || count == 0 || !in_namespace())
		return renguin_encode(result);
	for (ssize_t i = 0; i < result; i++) {
		uint32 gid;
		uint64 address = list + i * sizeof(uint32);
		if (renguin_copy_in(&gid, address, sizeof(gid)) != B_OK)
			return -LX_EFAULT;
		gid = renguin_linux_gid(gid);
		if (renguin_copy_out(address, &gid, sizeof(gid)) != B_OK)
			return -LX_EFAULT;
	}
	return result;
}


/*!	R2: inside a user namespace other than the first, Linux's
	may_setgroups(): CAP_SETGID there, a written gid_map and setgroups not
	denied (EPERM), then every group mapped (EINVAL).
*/
int64
renguin_sys_setgroups(int64 count, uint64 list)
{
	if (in_namespace()) {
		if (!renguin_capable(6) || !renguin_userns_setgroups_allowed())
			return -LX_EPERM;
	}
	if ((int32)count < 0 || count > 65536)	// NGROUPS_MAX
		return -LX_EINVAL;
	if (!in_namespace() || count == 0) {
		return renguin_encode(_user_setgroups((int32)count,
			(const gid_t*)(addr_t)list));
	}
	uint32* groups = (uint32*)malloc(count * sizeof(uint32));
	if (groups == NULL)
		return -LX_ENOMEM;
	MemoryDeleter groupsDeleter(groups);
	if (renguin_copy_in(groups, list, count * sizeof(uint32)) != B_OK)
		return -LX_EFAULT;
	for (int64 i = 0; i < count; i++) {
		if (!renguin_host_gid(groups[i], &groups[i]))
			return -LX_EINVAL;
	}
	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	uint64 userGroups = renguin_scratch_put(&scratch, groups,
		count * sizeof(uint32));
	if (userGroups == 0)
		return -LX_ENOMEM;
	return renguin_encode(_user_setgroups((int32)count,
		(const gid_t*)(addr_t)userGroups));
}


// #pragma mark - resource usage


struct linux_sysinfo {
	int64	uptime;
	uint64	loads[3];
	uint64	totalram;
	uint64	freeram;
	uint64	sharedram;
	uint64	bufferram;
	uint64	totalswap;
	uint64	freeswap;
	uint16	procs;
	uint16	pad;
	uint64	totalhigh;
	uint64	freehigh;
	uint32	mem_unit;
	char	reserved[4];
};
static_assert(sizeof(linux_sysinfo) == 112, "Linux ABI");

struct linux_tms {
	int64	tms_utime;
	int64	tms_stime;
	int64	tms_cutime;
	int64	tms_cstime;
};

struct linux_rusage {
	linux_timeval	ru_utime;
	linux_timeval	ru_stime;
	int64			ru_maxrss;
	int64			ru_ixrss;
	int64			ru_idrss;
	int64			ru_isrss;
	int64			ru_minflt;
	int64			ru_majflt;
	int64			ru_nswap;
	int64			ru_inblock;
	int64			ru_oublock;
	int64			ru_msgsnd;
	int64			ru_msgrcv;
	int64			ru_nsignals;
	int64			ru_nvcsw;
	int64			ru_nivcsw;
};
static_assert(sizeof(linux_rusage) == 144, "Linux ABI");

#define LX_RUSAGE_SELF		0
#define LX_RUSAGE_CHILDREN	(-1)
#define LX_RUSAGE_THREAD	1

// USER_HZ: the unit of times() and /proc tick counts.
#define LX_USER_HZ			100


int64
renguin_sys_sysinfo(uint64 buffer)
{
	system_info info;
	get_system_info(&info);

	linux_sysinfo out;
	memset(&out, 0, sizeof(out));
	out.uptime = system_time() / 1000000;
	// Haiku keeps no load averages; 0 is what an idle Linux system shows.
	out.totalram = info.max_pages * B_PAGE_SIZE;
	out.freeram = info.free_memory;
	out.bufferram = info.block_cache_pages * B_PAGE_SIZE;
	out.totalswap = info.max_swap_pages * B_PAGE_SIZE;
	out.freeswap = info.free_swap_pages * B_PAGE_SIZE;
	out.procs = (uint16)min_c(info.used_threads, (uint32)0xffff);
	out.mem_unit = 1;
	if (renguin_copy_out(buffer, &out, sizeof(out)) != B_OK)
		return -LX_EFAULT;
	return 0;
}


static void
timeval_from(bigtime_t time, linux_timeval* value)
{
	value->tv_sec = time / 1000000;
	value->tv_usec = time % 1000000;
}


int64
renguin_sys_times(uint64 buffer)
{
	team_id team = thread_get_current_thread()->team->id;
	team_usage_info self = {}, children = {};
	get_team_usage_info(team, B_TEAM_USAGE_SELF, &self);
	get_team_usage_info(team, B_TEAM_USAGE_CHILDREN, &children);

	if (buffer != 0) {
		linux_tms out;
		out.tms_utime = self.user_time / (1000000 / LX_USER_HZ);
		out.tms_stime = self.kernel_time / (1000000 / LX_USER_HZ);
		out.tms_cutime = children.user_time / (1000000 / LX_USER_HZ);
		out.tms_cstime = children.kernel_time / (1000000 / LX_USER_HZ);
		if (renguin_copy_out(buffer, &out, sizeof(out)) != B_OK)
			return -LX_EFAULT;
	}
	// Ticks since an arbitrary point: boot, as on Linux.
	return system_time() / (1000000 / LX_USER_HZ);
}


int64
renguin_sys_getrusage(int64 who, uint64 buffer)
{
	linux_rusage out;
	memset(&out, 0, sizeof(out));
	Thread* thread = thread_get_current_thread();

	switch ((int32)who) {
		case LX_RUSAGE_SELF:
		case LX_RUSAGE_CHILDREN:
		{
			team_usage_info usage = {};
			status_t status = get_team_usage_info(thread->team->id,
				(int32)who == LX_RUSAGE_SELF
					? B_TEAM_USAGE_SELF : B_TEAM_USAGE_CHILDREN, &usage);
			if (status != B_OK)
				return renguin_encode(status);
			timeval_from(usage.user_time, &out.ru_utime);
			timeval_from(usage.kernel_time, &out.ru_stime);
			if ((int32)who == LX_RUSAGE_SELF) {
				// Peak resident size is not tracked; the current one is
				// the closest.
				uint64 resident = 0;
				area_info area;
				ssize_t cookie = 0;
				while (get_next_area_info(thread->team->id, &cookie, &area)
						== B_OK) {
					resident += area.ram_size;
				}
				out.ru_maxrss = resident / 1024;
			}
			break;
		}
		case LX_RUSAGE_THREAD:
		{
			thread_info info;
			status_t status = get_thread_info(thread->id, &info);
			if (status != B_OK)
				return renguin_encode(status);
			timeval_from(info.user_time, &out.ru_utime);
			timeval_from(info.kernel_time, &out.ru_stime);
			break;
		}
		default:
			return -LX_EINVAL;
	}

	if (renguin_copy_out(buffer, &out, sizeof(out)) != B_OK)
		return -LX_EFAULT;
	return 0;
}


// #pragma mark - scheduling


#define LX_PRIO_PROCESS		0
#define LX_PRIO_PGRP		1
#define LX_PRIO_USER		2

#define LX_SCHED_OTHER		0
#define LX_SCHED_FIFO		1
#define LX_SCHED_RR			2
#define LX_SCHED_BATCH		3
#define LX_SCHED_IDLE		5
#define LX_SCHED_DEADLINE	6


static bool
target_exists(int64 pid)
{
	if ((int32)pid == 0)
		return true;
	thread_info info;
	team_info teamInfo;
	return get_team_info((team_id)pid, &teamInfo) == B_OK
		|| get_thread_info((thread_id)pid, &info) == B_OK;
}


/*!	Nice values on Haiku's thread priorities (batch 10). Linux's nice is
	per thread (PRIO_PROCESS with a thread ID, 0 for the caller; a process
	ID names its main thread), and so are Haiku's priorities. Positive
	nice lowers the priority by one step per two (nice 10 is
	B_LOW_PRIORITY, 5; 19 is 1); negative nice raises it by one per four,
	at most to B_DISPLAY_PRIORITY (15), so a Linux program cannot outrank
	the desktop. Chromium marks its background and utility threads this
	way; build tools run under "nice" stay out of the desktop's way. The
	value set is kept with the thread, so getpriority() returns it exactly.
	PRIO_PGRP and PRIO_USER are accepted and not applied.
*/
static int32
priority_for_nice(int32 nice)
{
	if (nice > 0)
		return std::max((int32)B_LOWEST_ACTIVE_PRIORITY, B_NORMAL_PRIORITY
			- (nice + 1) / 2);
	return std::min((int32)B_DISPLAY_PRIORITY, B_NORMAL_PRIORITY
		+ (-nice + 3) / 4);
}


static int32
nice_for_priority(int32 priority)
{
	if (priority < B_NORMAL_PRIORITY)
		return std::min(19, (B_NORMAL_PRIORITY - priority) * 2);
	return std::max(-20, -(priority - B_NORMAL_PRIORITY) * 4);
}


//! The thread PRIO_PROCESS \a who names in the caller's team, or -1.
static thread_id
nice_target(int64 who)
{
	if ((int32)who == 0)
		return thread_get_current_thread()->id;
	Thread* thread = Thread::Get((thread_id)who);
	if (thread == NULL)
		return -1;
	thread_id id = thread->id;
	thread->ReleaseReference();
	return id;
}


/*!	Batch 20 (LTP getpriority02): whether a PRIO_PGRP or PRIO_USER target
	exists. 0 is the caller's own; a negative ID names nothing (ESRCH, as on
	Linux); a group must exist. A user ID is not looked up further: the
	values are accepted and not applied (above), and any non-negative ID
	stays accepted as before.
*/
static bool
group_target_exists(int64 which, int64 who)
{
	if ((int32)who == 0)
		return true;
	if ((int32)who < 0)
		return false;
	if (which != LX_PRIO_PGRP)
		return true;
	ProcessGroup* group = ProcessGroup::Get((pid_t)who);
	if (group == NULL)
		return false;
	group->ReleaseReference();
	return true;
}


/*!	getpriority(): the raw call returns 20 - nice (the C library converts).
*/
int64
renguin_sys_getpriority(int64 which, int64 who)
{
	if (which < LX_PRIO_PROCESS || which > LX_PRIO_USER)
		return -LX_EINVAL;
	if (which != LX_PRIO_PROCESS)
		return group_target_exists(which, who) ? 20 : -LX_ESRCH;
	thread_id target = nice_target(who);
	if (target < 0)
		return target_exists(who) ? 20 : -LX_ESRCH;
	int32 nice = 0;
	Thread* thread = Thread::Get(target);
	if (thread != NULL) {
		renguin_thread* data = (renguin_thread*)thread->personality_data;
		if (data != NULL && data->nice_set
			&& thread->team == thread_get_current_thread()->team) {
			nice = data->nice;
		} else
			nice = nice_for_priority(thread->priority);
		thread->ReleaseReference();
	}
	return 20 - nice;
}


int64
renguin_sys_setpriority(int64 which, int64 who, int64 nice)
{
	if (which < LX_PRIO_PROCESS || which > LX_PRIO_USER)
		return -LX_EINVAL;
	if (which != LX_PRIO_PROCESS)
		return group_target_exists(which, who) ? 0 : -LX_ESRCH;
	thread_id target = nice_target(who);
	if (target < 0)
		return target_exists(who) ? 0 : -LX_ESRCH;
	int32 value = (int32)std::max((int64)-20, std::min((int64)19, nice));
	status_t status = set_thread_priority(target, priority_for_nice(value));
	if (status < B_OK)
		return renguin_encode(status);
	Thread* thread = Thread::Get(target);
	if (thread != NULL) {
		renguin_thread* data = (renguin_thread*)thread->personality_data;
		if (data != NULL
			&& thread->team == thread_get_current_thread()->team) {
			data->nice = (int8)value;
			data->nice_set = true;
		}
		thread->ReleaseReference();
	}
	return 0;
}


int64
renguin_sys_sched_getscheduler(int64 pid)
{
	if ((int32)pid < 0)
		return -LX_EINVAL;
	if (!target_exists(pid))
		return -LX_ESRCH;
	return LX_SCHED_OTHER;
}


int64
renguin_sys_sched_setscheduler(int64 pid, uint64 policy, uint64 param)
{
	if ((int32)pid < 0 || param == 0)
		return -LX_EINVAL;
	if (!target_exists(pid))
		return -LX_ESRCH;
	int32 priority;
	if (renguin_copy_in(&priority, param, sizeof(priority)) != B_OK)
		return -LX_EFAULT;
	switch (policy & ~(uint64)0x40000000) {		// SCHED_RESET_ON_FORK
		case LX_SCHED_OTHER:
		case LX_SCHED_BATCH:
		case LX_SCHED_IDLE:
			return priority == 0 ? 0 : -LX_EINVAL;
		case LX_SCHED_FIFO:
		case LX_SCHED_RR:
			return -LX_EPERM;		// no real-time policies
		default:
			return -LX_EINVAL;
	}
}


int64
renguin_sys_sched_getparam(int64 pid, uint64 param)
{
	if ((int32)pid < 0 || param == 0)
		return -LX_EINVAL;
	if (!target_exists(pid))
		return -LX_ESRCH;
	int32 priority = 0;
	if (renguin_copy_out(param, &priority, sizeof(priority)) != B_OK)
		return -LX_EFAULT;
	return 0;
}


int64
renguin_sys_sched_setparam(int64 pid, uint64 param)
{
	if ((int32)pid < 0 || param == 0)
		return -LX_EINVAL;
	if (!target_exists(pid))
		return -LX_ESRCH;
	int32 priority;
	if (renguin_copy_in(&priority, param, sizeof(priority)) != B_OK)
		return -LX_EFAULT;
	return priority == 0 ? 0 : -LX_EINVAL;
}


int64
renguin_sys_sched_get_priority(uint64 policy, bool maximum)
{
	switch (policy) {
		case LX_SCHED_FIFO:
		case LX_SCHED_RR:
			return maximum ? 99 : 1;
		case LX_SCHED_OTHER:
		case LX_SCHED_BATCH:
		case LX_SCHED_IDLE:
		case LX_SCHED_DEADLINE:
			// no static priority: 0 for
			// both as on Linux (batch 20, LTP sched_get_priority_max01)
			return 0;
		default:
			return -LX_EINVAL;
	}
}


// R19: struct sched_attr (sched_setattr(2)); SCHED_ATTR_SIZE_VER0 is 48
// bytes, VER1 (with the utilisation clamps) 56
struct linux_sched_attr {
	uint32	size;
	uint32	sched_policy;
	uint64	sched_flags;
	int32	sched_nice;
	uint32	sched_priority;
	uint64	sched_runtime;
	uint64	sched_deadline;
	uint64	sched_period;
	uint32	sched_util_min;
	uint32	sched_util_max;
};
#define LX_SCHED_ATTR_SIZE_VER0		48
#define LX_SCHED_FLAG_RESET_ON_FORK	0x01
#define LX_SCHED_FLAG_RECLAIM		0x02
#define LX_SCHED_FLAG_DL_OVERRUN	0x04
#define LX_SCHED_FLAG_KEEP_POLICY	0x08
#define LX_SCHED_FLAG_KEEP_PARAMS	0x10
#define LX_SCHED_FLAG_UTIL_CLAMP	0x60
#define LX_SCHED_FLAG_ALL			0x7f


/*!	R19: sched_getattr(). Every thread is SCHED_OTHER (Renguin has no
	real-time policies for Linux programs, see sched_setscheduler()), with
	the nice value getpriority() reports.
*/
int64
renguin_sys_sched_getattr(int64 pid, uint64 userAttr, uint64 size,
	uint64 flags)
{
	if ((int32)pid < 0 || userAttr == 0 || flags != 0
		|| size < LX_SCHED_ATTR_SIZE_VER0 || size > B_PAGE_SIZE) {
		return -LX_EINVAL;
	}
	if (!target_exists(pid))
		return -LX_ESRCH;

	int64 priority = renguin_sys_getpriority(LX_PRIO_PROCESS, pid);
	if (priority < 0)
		return priority;

	linux_sched_attr attr;
	memset(&attr, 0, sizeof(attr));
	size_t length = std::min((size_t)size, sizeof(attr));
	attr.size = length;
	attr.sched_policy = LX_SCHED_OTHER;
	attr.sched_nice = 20 - (int32)priority;
	attr.sched_util_max = 1024;		// SCHED_CAPACITY_SCALE: no clamp
	if (renguin_copy_out(userAttr, &attr, length) != B_OK)
		return -LX_EFAULT;
	return 0;
}


/*!	R19: sched_setattr(). The normal policies with a nice value (set as
	setpriority() sets it); the real-time and deadline ones are EPERM, as
	for an unprivileged process; utilisation clamps are EOPNOTSUPP (Linux
	without CONFIG_UCLAMP_TASK).
*/
int64
renguin_sys_sched_setattr(int64 pid, uint64 userAttr, uint64 flags)
{
	if ((int32)pid < 0 || userAttr == 0 || flags != 0)
		return -LX_EINVAL;

	uint32 size;
	if (renguin_copy_in(&size, userAttr, sizeof(size)) != B_OK)
		return -LX_EFAULT;
	if (size == 0)
		size = LX_SCHED_ATTR_SIZE_VER0;
	if (size < LX_SCHED_ATTR_SIZE_VER0 || size > B_PAGE_SIZE) {
		// Linux writes its own size back and answers E2BIG
		uint32 kernelSize = sizeof(linux_sched_attr);
		renguin_copy_out(userAttr, &kernelSize, sizeof(kernelSize));
		return -LX_E2BIG;
	}
	linux_sched_attr attr;
	memset(&attr, 0, sizeof(attr));
	if (renguin_copy_in(&attr, userAttr,
			std::min((size_t)size, sizeof(attr))) != B_OK) {
		return -LX_EFAULT;
	}
	if (!target_exists(pid))
		return -LX_ESRCH;

	if ((attr.sched_flags & ~(uint64)LX_SCHED_FLAG_ALL) != 0)
		return -LX_EINVAL;
	if ((attr.sched_flags & LX_SCHED_FLAG_UTIL_CLAMP) != 0)
		return -LX_EOPNOTSUPP;

	if ((attr.sched_flags & LX_SCHED_FLAG_KEEP_POLICY) == 0) {
		switch (attr.sched_policy) {
			case LX_SCHED_OTHER:
			case LX_SCHED_BATCH:
			case LX_SCHED_IDLE:
				if (attr.sched_priority != 0)
					return -LX_EINVAL;
				break;
			case LX_SCHED_FIFO:
			case LX_SCHED_RR:
				if (attr.sched_priority < 1 || attr.sched_priority > 99)
					return -LX_EINVAL;
				return -LX_EPERM;
			case LX_SCHED_DEADLINE:
			{
				// batch 20 (LTP sched_setattr02): the parameters are
				// checked before the permission (__checkparam_dl(), in
				// __sched_setscheduler() ahead of the capability check):
				// a deadline, a runtime of at least 1024 ns and not above
				// the deadline, a deadline not above a given period, the
				// top bit clear
				const uint64 kTopBit = (uint64)1 << 63;
				uint64 period = attr.sched_period != 0
					? attr.sched_period : attr.sched_deadline;
				if (attr.sched_deadline == 0 || attr.sched_runtime < 1024
					|| ((attr.sched_deadline | attr.sched_period) & kTopBit)
						!= 0
					|| attr.sched_runtime > attr.sched_deadline
					|| attr.sched_deadline > period) {
					return -LX_EINVAL;
				}
				return -LX_EPERM;
			}
			default:
				return -LX_EINVAL;
		}
	}

	if ((attr.sched_flags & LX_SCHED_FLAG_KEEP_PARAMS) != 0)
		return 0;
	return renguin_sys_setpriority(LX_PRIO_PROCESS, pid, attr.sched_nice);
}


int64
renguin_sys_sched_rr_get_interval(int64 pid, uint64 interval)
{
	if ((int32)pid < 0)
		return -LX_EINVAL;
	if (!target_exists(pid))
		return -LX_ESRCH;
	linux_timespec value = { 0, 100000000 };	// Linux's default RR slice
	if (renguin_copy_out(interval, &value, sizeof(value)) != B_OK)
		return -LX_EFAULT;
	return 0;
}


/*!	personality() (R13b; security model section 7): PER_LINUX (0) and
	PER_LINUX32 (8, uname() then says "i686", as for setarch i386) are
	kept per team, inherited at fork and kept at exec; a query
	(0xffffffff) returns the current value. Every other value, flags such
	as ADDR_NO_RANDOMIZE included, is EINVAL: their effects are not
	available, and accepting them would report what is not done (rule
	2.1). A documented deviation: Linux accepts any value.
*/
int64
renguin_sys_personality(uint64 persona)
{
	renguin_team* data = renguin_current_team();
	uint32 current = data != NULL ? data->persona : RENGUIN_PER_LINUX;
	if ((uint32)persona == 0xffffffff)
		return current;
	// (review of #129, point 3: the value as Linux's unsigned int argument
	// reads it: the upper half of the register does not count, so
	// 0x100000008 is PER_LINUX32, as on Linux)
	if ((uint32)persona != RENGUIN_PER_LINUX
		&& (uint32)persona != RENGUIN_PER_LINUX32) {
		return -LX_EINVAL;
	}
	if (data != NULL)
		data->persona = (uint32)persona;
	return current;
}
