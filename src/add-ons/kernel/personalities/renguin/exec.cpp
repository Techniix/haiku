/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * Linux process creation: clone (process-style), fork, vfork, execve, wait4.
 *
 * FreeBSD counterparts: sys/compat/linux/linux_fork.c (linux_fork(),
 * linux_vfork(), linux_clone_proc()), linux_misc.c (linux_wait4(),
 * linux_execve() via kern_execve()) and the wait-status conversion in
 * linux_misc.c (linux_to_bsd_waitopts()/bsd_to_linux_wstat()).
 *
 * fork: Haiku's _user_fork() copies the address space and the calling
 * thread's syscall frame; the child resumes in userland right after the
 * syscall with rax = 0. The kernel patch's fork hook gives the child the
 * Linux personality (renguin_team_forked() below) and keeps Haiku from
 * touching the child's thread pointer and signal deferral.
 *
 * Threads (CLONE_THREAD and friends) are created in threads.cpp; clone()
 * hands thread-style requests over to it.
 *
 * execve: Haiku has no kernel-side exec that takes kernel buffers
 * (exec_team() is static in team.cpp), so the arguments are written, in
 * libroot's flat format, to a temporary area in the program's own address
 * space and passed to _user_exec(). Shebang scripts are handled here, as the
 * Linux kernel does in binfmt_script; on Haiku that is libroot's job, and
 * Linux programs don't use libroot.
 */


#include "renguin.h"
#include "linux_defs.h"

#include <string.h>

#include <KernelExport.h>
#include <OS.h>

#include <AutoDeleter.h>

#include <arch/x86/arch_thread.h>
#include <arch/x86/64/iframe.h>
#include <kernel.h>
#include <syscalls.h>
#include <team.h>
#include <thread.h>
#include <user_runtime.h>
#include <util/AutoLock.h>
#include <util/ThreadAutoLock.h>
#include <fs/fd.h>
#include <vfs.h>
#include <vm/vm.h>

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>


// clone() flags (include/uapi/linux/sched.h).
#define LX_CSIGNAL				0x000000ff
#define LX_CLONE_VM				0x00000100
#define LX_CLONE_FS				0x00000200
#define LX_CLONE_FILES			0x00000400
#define LX_CLONE_SIGHAND		0x00000800
#define LX_CLONE_PIDFD			0x00001000
#define LX_CLONE_PTRACE			0x00002000
#define LX_CLONE_VFORK			0x00004000
#define LX_CLONE_PARENT			0x00008000
#define LX_CLONE_THREAD			0x00010000
#define LX_CLONE_SYSVSEM		0x00040000
#define LX_CLONE_SETTLS			0x00080000
#define LX_CLONE_PARENT_SETTID	0x00100000
#define LX_CLONE_CHILD_CLEARTID	0x00200000
#define LX_CLONE_DETACHED		0x00400000
#define LX_CLONE_UNTRACED		0x00800000
#define LX_CLONE_CHILD_SETTID	0x01000000
#define LX_CLONE_NEWTIME		0x00000080	// clone3() only (CSIGNAL's bits)
#define LX_CLONE_NEWNS			0x00020000
#define LX_CLONE_NEWCGROUP		0x02000000
#define LX_CLONE_NEWUTS			0x04000000
#define LX_CLONE_NEWIPC			0x08000000
#define LX_CLONE_NEWUSER		0x10000000
#define LX_CLONE_NEWPID			0x20000000
#define LX_CLONE_NEWNET			0x40000000

// wait4() options.
#define LX_WNOHANG		0x00000001
#define LX_WUNTRACED	0x00000002
#define LX_WCONTINUED	0x00000008
#define LX_WNOTHREAD	0x20000000
#define LX_WALL			0x40000000
#define LX_WCLONE		0x80000000

#define LX_ENOEXEC		8
#define LX_ECHILD		10

static const int kMaxInterpreterDepth = 4;		// as Linux (binfmt_script)
static const size_t kShebangMax = 256;			// BINPRM_BUF_SIZE
static const uint32 kMaxArgs = 128 * 1024;


/*!	What the parent asked clone() for, handed to renguin_team_forked(),
	which runs in the parent's thread during _user_fork(). Passed through the
	calling thread's renguin_thread for the duration of the call.
*/
struct renguin_fork_request {
	uint64	flags;
	uint64	child_tid;
	struct renguin_userns* userns;
		// R2: clone(CLONE_NEWUSER)'s new namespace for the child, or NULL
	struct renguin_mntns* mntns;
		// R3a: clone(CLONE_NEWNS)'s new mount namespace, or NULL
	struct renguin_pidns* pidns;
		// R4: clone(CLONE_NEWPID)'s new PID namespace, or NULL
	struct renguin_pid_reservation* reservation;
		// R4 review: the numbers renguin_pidns_fork_check() set aside
	struct renguin_simplens** simplens;
		// R4 PR B: clone()'s new UTS, IPC, network and cgroup namespaces
		// (RENGUIN_SIMPLE_NS_KINDS entries, NULL where none)
};


// #pragma mark - fork


/*!	Kernel fork hook: called in the parent during fork_team(), after the
	address space has been copied. The child gets its own copy of the team
	data.
*/
status_t
renguin_team_forked(Team* parent, Team* child)
{
	renguin_team* parentData = (renguin_team*)parent->personality_data;
	if (parentData == NULL)
		return B_OK;

	renguin_team* data = (renguin_team*)malloc(sizeof(renguin_team));
	if (data == NULL)
		return B_NO_MEMORY;
	{
		// Another thread may be moving the break.
		MutexLocker locker(parentData->lock);
		memcpy(data, parentData, sizeof(*data));
		// R6: the share (if any) is joined below, with a reference
		data->fs_share = NULL;
		// PR #101: the parent's list of free scratch slots is not the
		// child's (renguin_scratch_forked() below starts it afresh)
		data->scratch_free_slots = NULL;
		data->scratch_free_count = 0;
		data->scratch_free_capacity = 0;
		data->scratch_next_slot = 0;
		// batch 20: Linux's copy_process() clears pdeath_signal
		data->pdeath_signal = 0;
		// batch 17 (R1a): the child's main thread has the forking thread's
		// seccomp mode and no_new_privs (rule 2.5), from its first
		// instruction; R1b: and its filter chain, shared with a reference
		// (the memcpy() copied the parent's pointer without one). R1c:
		// copied under the lock TSYNC writes it under, so the child gets
		// the forking thread's confinement from before another thread's
		// TSYNC or after it, never a mix.
		const renguin_confinement forking = renguin_current_confinement();
		renguin_confinement_copy(&data->initial_confinement, &forking);
	}

	// R2: the child's user namespace: its parent's, or the one clone()
	// made for it (security model section 4.2), whose capabilities it
	// then holds. The membership list (userns.cpp) holds the reference;
	// a fork that fails later releases it with the team
	// (renguin_team_released()).
	{
		renguin_thread* forkingData = (renguin_thread*)
			thread_get_current_thread()->personality_data;
		renguin_fork_request* request = forkingData != NULL
			? forkingData->fork_request : NULL;
		renguin_userns* ns = request != NULL && request->userns != NULL
			? request->userns : parentData->userns;
		if (renguin_userns_forked(child->id, ns) != B_OK) {
			renguin_confinement_put(&data->initial_confinement);
			free(data);
			return B_NO_MEMORY;
		}
		data->userns = ns;
		if (request != NULL && request->userns != NULL)
			renguin_userns_enter_new(data, child);

		// R3a: and its mount namespace, the same way
		renguin_mntns* mntns = request != NULL && request->mntns != NULL
			? request->mntns : parentData->mntns;
		if (renguin_mntns_forked(child->id, mntns) != B_OK) {
			renguin_userns_team_gone(child->id);
			renguin_confinement_put(&data->initial_confinement);
			free(data);
			return B_NO_MEMORY;
		}
		data->mntns = mntns;
		data->start_generation = 0;
		if (request != NULL && request->mntns != NULL)
			data->initial_confinement.namespaced = true;

		// R4: and its PID namespace: its parent's pid_for_children, or the
		// one clone(CLONE_NEWPID) made, where it takes the numbers
		// renguin_pidns_fork_check() set aside (cannot fail)
		renguin_pidns_forked(parent, child, data,
			request != NULL ? request->reservation : NULL);

		// R4 PR B: and the UTS, IPC, network and cgroup namespaces (a
		// failure leaves the team to fork_team()'s error path, which frees
		// it since the R4 review; its reserved numbers go with it)
		if (renguin_simplens_forked(child->id, data, parentData,
				request != NULL ? request->simplens : NULL) != B_OK) {
			renguin_pidns_team_gone(child->id, true, true);
			renguin_mntns_team_gone(child->id);
			renguin_userns_team_gone(child->id);
			renguin_confinement_put(&data->initial_confinement);
			free(data);
			return B_NO_MEMORY;
		}
	}

	// Area and image IDs differ in the child. The heap area is at the same
	// address; renguin_sys_brk() looks it up when it first needs it.
	data->brk_area = data->brk_mapped_end > data->brk_start
		? RENGUIN_BRK_AREA_LOOKUP : -1;
	data->app_image = -1;
	data->fork_clear_child_tid = 0;
	data->fork_set_child_tid = 0;

	// Only the calling thread is copied, as on Linux; the child starts with
	// an empty thread list, and its main thread gets its data when it first
	// runs (renguin_thread_entering_userspace()).
	renguin_team_threads_init(data);
	renguin_timers_init(data);

	renguin_thread* threadData = (renguin_thread*)
		thread_get_current_thread()->personality_data;
	renguin_fork_request* request
		= threadData != NULL ? threadData->fork_request : NULL;
	data->fork_unmapped_blocked
		= threadData != NULL ? threadData->unmapped_blocked : 0;
	if (request != NULL) {
		if ((request->flags & LX_CLONE_CHILD_SETTID) != 0)
			data->fork_set_child_tid = request->child_tid;
		if ((request->flags & LX_CLONE_CHILD_CLEARTID) != 0)
			data->fork_clear_child_tid = request->child_tid;
	}

	data->fork_gs_base = thread_get_current_thread()->arch_info.user_gs_base;

	// PR C, PR #101: fork_team() copied the scratch areas of the parent's
	// threads into the child; they go, so that the child neither shares nor
	// keeps them (its threads make their own, in a window of its own)
	renguin_scratch_forked(child, data);

	// the executable: the child holds a reference of its own (the memcpy()
	// copied the pointer)
	if (data->exe_vnode != NULL)
		vfs_acquire_vnode(data->exe_vnode);

	// R6: clone(CLONE_FS) shares the root, working directory and umask
	// (fsshare.cpp; renguin_clone() made the parent's share)
	renguin_fs_share_forked(parentData, data,
		request != NULL && (request->flags & LX_CLONE_FS) != 0);

	child->personality_data = data;

	// R7: a traced parent's tracer may trace the child from its start
	// (PTRACE_O_TRACEFORK, TRACEVFORK, TRACECLONE)
	renguin_ptrace_new_child(child->id, child->id, 0, false);
	return B_OK;
}


/*!	R2 (security model section 4.1): copy_process()'s checks of the
	namespace flags, for clone() and clone3() alike, before anything else
	looks at them: CLONE_NEWUSER or CLONE_NEWNS with CLONE_FS, and
	CLONE_NEWUSER or CLONE_NEWPID with CLONE_THREAD, are EINVAL as on
	Linux; the kinds R3 and R4 bring are EINVAL until then (rule 2.1).
	CLONE_NEWTIME shares CSIGNAL's bit in clone() and is checked by
	clone3() only.
*/
int64
renguin_clone_namespace_check(uint64 flags, bool clone3)
{
	if ((flags & (LX_CLONE_NEWNS | LX_CLONE_FS))
			== (LX_CLONE_NEWNS | LX_CLONE_FS)
		|| (flags & (LX_CLONE_NEWUSER | LX_CLONE_FS))
			== (LX_CLONE_NEWUSER | LX_CLONE_FS)) {
		return -LX_EINVAL;
	}
	if ((flags & LX_CLONE_THREAD) != 0
		&& (flags & (LX_CLONE_NEWUSER | LX_CLONE_NEWPID)) != 0) {
		return -LX_EINVAL;
	}
	// R4 PR B: copy_process(): CLONE_SYSVSEM with CLONE_NEWIPC is EINVAL.
	// **Deviation:** Linux gives a thread made with a CLONE_NEW* flag a
	// namespace of its own; Haiku's threads share their team's, so that is
	// EINVAL here.
	if ((flags & (LX_CLONE_NEWIPC | LX_CLONE_SYSVSEM))
			== (LX_CLONE_NEWIPC | LX_CLONE_SYSVSEM)) {
		return -LX_EINVAL;
	}
	if ((flags & LX_CLONE_THREAD) != 0
		&& (flags & (LX_CLONE_NEWNS | LX_CLONE_NEWUTS | LX_CLONE_NEWIPC
			| LX_CLONE_NEWNET | LX_CLONE_NEWCGROUP)) != 0) {
		return -LX_EINVAL;
	}
	if (clone3 && (flags & LX_CLONE_NEWTIME) != 0)
		return -LX_EINVAL;
	return 0;
}


int64
renguin_sys_clone(uint64 flags, uint64 newStack, uint64 parentTid,
	uint64 childTid, uint64 tls)
{
	// R4: clone()'s CLONE_PIDFD returns the descriptor where parent_tid
	// points, so the two cannot be asked for together (copy_process())
	if ((flags & LX_CLONE_PIDFD) != 0
		&& (flags & LX_CLONE_PARENT_SETTID) != 0) {
		return -LX_EINVAL;
	}
	return renguin_clone(flags, newStack, parentTid, childTid, tls, false,
		(flags & LX_CLONE_PIDFD) != 0 ? parentTid : 0);
}


int64
renguin_clone(uint64 flags, uint64 newStack, uint64 parentTid,
	uint64 childTid, uint64 tls, bool clone3, uint64 pidfdAddress)
{
	int64 checked = renguin_clone_namespace_check(flags, clone3);
	if (checked != 0)
		return checked;
	// R4: CLONE_PIDFD with CLONE_THREAD or CLONE_DETACHED is EINVAL
	// (Linux 6.1, before PIDFD_THREAD)
	if ((flags & LX_CLONE_PIDFD) != 0
		&& (flags & (LX_CLONE_THREAD | LX_CLONE_DETACHED)) != 0) {
		return -LX_EINVAL;
	}
	if (renguin_is_thread_clone(flags))
		return renguin_clone_thread(flags, newStack, parentTid, childTid, tls);

	(void)tls;
	uint64 cloneFlags = flags & ~(uint64)LX_CSIGNAL;

	// Process-style clone only. CLONE_VM|CLONE_VFORK (glibc's and musl's
	// posix_spawn(), behind system() and popen()) is run as a fork on the
	// given stack: the child gets a copy of the memory instead of sharing it.
	// That is enough for spawn helpers, which only exec or _exit, and report
	// errors through a pipe (musl) or exit status 127 (glibc).
	bool vforkSpawn = (cloneFlags & (LX_CLONE_VM | LX_CLONE_VFORK))
		== (LX_CLONE_VM | LX_CLONE_VFORK);
	uint64 supported = LX_CLONE_VFORK | LX_CLONE_PARENT_SETTID
		| LX_CLONE_CHILD_SETTID | LX_CLONE_CHILD_CLEARTID | LX_CLONE_DETACHED
		| LX_CLONE_UNTRACED | LX_CLONE_PTRACE | LX_CLONE_NEWUSER
		| LX_CLONE_NEWNS | LX_CLONE_NEWPID | LX_CLONE_PIDFD
		| LX_CLONE_NEWUTS | LX_CLONE_NEWIPC | LX_CLONE_NEWNET
		| LX_CLONE_NEWCGROUP | LX_CLONE_FS;
	if (vforkSpawn)
		supported |= LX_CLONE_VM;
	if ((cloneFlags & ~supported) != 0) {
		dprintf("renguin: team %" B_PRId32 ": clone flags %#" B_PRIx64
			" not supported\n", thread_get_current_thread()->team->id,
			cloneFlags);
		return -LX_ENOSYS;
	}
	if (newStack != 0 && !IS_USER_ADDRESS((addr_t)newStack))
		return -LX_EINVAL;
	// R6: CLONE_FS (Chromium's sandbox, ChrootToSafeEmptyDir()): the
	// parent's share of its file system information, made now so that the
	// fork hook cannot fail on it (fsshare.cpp)
	if ((cloneFlags & LX_CLONE_FS) != 0
		&& renguin_fs_share_prepare() != B_OK) {
		return -LX_ENOMEM;
	}

	iframe* frame = x86_get_user_iframe();
	if (frame == NULL)
		return -LX_EINVAL;

	// R2: CLONE_NEWUSER makes the child's namespace now, with the
	// caller's credentials (create_user_ns(): nesting, chroot(), the
	// creator mapped); the fork hook gives it to the child. The reference
	// made here goes once the fork is done.
	renguin_userns* newNamespace = NULL;
	if ((cloneFlags & LX_CLONE_NEWUSER) != 0) {
		status_t created = renguin_userns_create_for_clone(&newNamespace);
		if (created != 0)
			return created;
	}
	struct NamespacePutter {
		renguin_userns* ns;
		~NamespacePutter() { renguin_userns_put(ns); }
	} namespacePutter = { newNamespace };

	// R3a: CLONE_NEWNS makes the child's mount namespace now: a copy of
	// the caller's table owned by the child's user namespace (the new one
	// with CLONE_NEWUSER, whose creator may make it; otherwise the
	// caller's, where CAP_SYS_ADMIN is needed)
	renguin_mntns* newMountNamespace = NULL;
	if ((cloneFlags & LX_CLONE_NEWNS) != 0) {
		renguin_team* data = renguin_current_team();
		status_t created = renguin_mntns_create_for_clone(
			newNamespace != NULL ? newNamespace
				: data != NULL ? data->userns : NULL,
			&newMountNamespace);
		if (created != 0)
			return created;
	}
	struct MountNamespacePutter {
		renguin_mntns* ns;
		~MountNamespacePutter() { renguin_mntns_put(ns); }
	} mountNamespacePutter = { newMountNamespace };

	// R4: CLONE_NEWPID makes the child's PID namespace now, below the
	// caller's pid_for_children, owned by the child's user namespace (with
	// CAP_SYS_ADMIN there); the child is its pid 1
	renguin_pidns* newPidNamespace = NULL;
	if ((cloneFlags & LX_CLONE_NEWPID) != 0) {
		renguin_team* data = renguin_current_team();
		int64 created = renguin_pidns_create_for_clone(
			newNamespace != NULL ? newNamespace
				: data != NULL ? data->userns : NULL,
			&newPidNamespace);
		if (created != 0)
			return created;
	}
	struct PidNamespacePutter {
		renguin_pidns* ns;
		~PidNamespacePutter() { renguin_pidns_put(ns); }
	} pidNamespacePutter = { newPidNamespace };

	// R4 PR B: CLONE_NEWUTS, CLONE_NEWIPC, CLONE_NEWNET and CLONE_NEWCGROUP
	// make the child's namespaces now, owned by its user namespace
	renguin_simplens* newSimple[RENGUIN_SIMPLE_NS_KINDS];
	{
		renguin_team* data = renguin_current_team();
		int64 created = renguin_simplens_create_for_clone(cloneFlags,
			newNamespace != NULL ? newNamespace
				: data != NULL ? data->userns : NULL,
			newSimple);
		if (created != 0)
			return created;
	}
	struct SimpleNamespacePutter {
		renguin_simplens** ns;
		~SimpleNamespacePutter() { renguin_simplens_put_all(ns); }
	} simpleNamespacePutter = { newSimple };

	// R4: no team is made in a namespace whose pid 1 has exited (checked
	// here: a fork hook that fails would leave the half-made team behind)
	// R4 review: the numbers are set aside now, so that the fork hook only
	// fills them in; what it does not take is given back below
	renguin_pid_reservation reservation;
	int64 forkCheck = renguin_pidns_fork_check(newPidNamespace, &reservation);
	if (forkCheck != 0)
		return forkCheck;
	struct ReservationReleaser {
		renguin_pid_reservation* reservation;
		~ReservationReleaser() { renguin_pidns_release(reservation); }
	} reservationReleaser = { &reservation };

	// R4: CLONE_PIDFD's address must take an int before the child exists,
	// as Linux copies the descriptor out before the child can run
	if (pidfdAddress != 0) {
		int32 placeholder = -1;
		if (renguin_copy_out(pidfdAddress, &placeholder, sizeof(placeholder))
				!= B_OK) {
			return -LX_EFAULT;
		}
	}

	// The child resumes from a copy of this syscall frame
	// (arch_store_fork_frame()). Give it the new stack, if any, and tell the
	// fork hook what was asked for.
	renguin_fork_request request = { cloneFlags, childTid, newNamespace,
		newMountNamespace, newPidNamespace, &reservation, newSimple };
	renguin_thread* threadData = NULL;
	if ((cloneFlags & (LX_CLONE_CHILD_SETTID | LX_CLONE_CHILD_CLEARTID
			| LX_CLONE_NEWUSER | LX_CLONE_NEWNS | LX_CLONE_NEWPID
			| LX_CLONE_NEWUTS | LX_CLONE_NEWIPC | LX_CLONE_NEWNET
			| LX_CLONE_NEWCGROUP | LX_CLONE_FS)) != 0
		|| reservation.ns != NULL) {
		threadData = renguin_current_thread_data(true);
		if (threadData == NULL)
			return -LX_ENOMEM;
		threadData->fork_request = &request;
	}
	uint64 savedStack = frame->user_sp;
	if (newStack != 0)
		frame->user_sp = newStack;

	// The foreign syscall entry points the frame at this thread's FPU save
	// area; the child must not inherit that pointer (a signal handled before
	// it first reaches userland would read another team's thread). Without
	// one, Haiku uses the initial FPU state, as for a native fork().
	void* savedFPU = frame->fpu;
	frame->fpu = NULL;

	// R7: a traced caller's fork, vfork or clone event (the fork hook)
	renguin_ptrace_fork_flags(flags);
	thread_id child = _user_fork();

	frame->fpu = savedFPU;
	frame->user_sp = savedStack;
	if (threadData != NULL)
		threadData->fork_request = NULL;

	if (child < 0)
		return renguin_encode(child);

	// R4: a namespace's pid 1 is watched from now on; the parent sees the
	// child by its number in the parent's own namespace
	renguin_pidns_child_started(child);
	int32 childView = renguin_pid_view(child);
	if ((cloneFlags & LX_CLONE_PARENT_SETTID) != 0)
		renguin_copy_out(parentTid, &childView, sizeof(childView));
	if (pidfdAddress != 0) {
		int32 pidfd = (int32)renguin_pidfd_for_child(child);
		renguin_copy_out(pidfdAddress, &pidfd, sizeof(pidfd));
	}
	return childView;
}


int64
renguin_sys_fork()
{
	return renguin_sys_clone(LX_SIGCHLD, 0, 0, 0, 0);
}


int64
renguin_sys_vfork()
{
	// A vfork() may always behave like fork().
	return renguin_sys_clone(LX_CLONE_VFORK | LX_SIGCHLD, 0, 0, 0, 0);
}


// #pragma mark - wait


/*!	R7: the wait of wait4() and waitid() (host \a pid, wait's conventions;
	Haiku \a flags). A team that traces nothing waits for its children
	(Haiku's wait), and \a _child is the result. A tracer waits for its
	children and its tracees together, on its children condition variable,
	which ptrace.cpp notifies too: the result is then either \a _child (0
	returned), or a tracee's report: its host thread ID in the low and its
	Linux wait status in the high 32 bits (and the ended flag in
	\a _ended), or a negative Linux errno (EINTR, restartable).
*/
static int64
wait_traced(int64 pid, uint32 flags, uint64 options, pid_t* _child,
	siginfo_t* userInfo, team_usage_info* userUsage, bool consume,
	bool* _ended = NULL)
{
	if (!renguin_ptrace_is_tracer()) {
		*_child = _user_wait_for_child((thread_id)pid, flags, userInfo,
			userUsage);
		return 0;
	}
	Team* team = thread_get_current_thread()->team;
	for (;;) {
		ConditionVariableEntry entry;
		if ((options & LX_WNOHANG) == 0)
			team->dead_children.condition_variable.Add(&entry);
		int32 status;
		bool ended;
		int64 traced = renguin_ptrace_wait(pid, consume, &status, &ended);
		if (traced > 0) {
			if (_ended != NULL)
				*_ended = ended;
			return ((int64)(uint32)status << 32) | (uint32)traced;
		}
		pid_t child = _user_wait_for_child((thread_id)pid, flags | WNOHANG,
			userInfo, userUsage);
		if (child == ECHILD && traced == 0)
			child = B_WOULD_BLOCK;		// tracees are left to wait for
		if (child != B_WOULD_BLOCK || (options & LX_WNOHANG) != 0) {
			*_child = child;
			return 0;
		}
		if (entry.Wait(B_CAN_INTERRUPT) == B_INTERRUPTED) {
			renguin_set_restart(RENGUIN_RESTART_SYS, NULL);
			return -LX_EINTR;
		}
	}
}


int64
renguin_sys_wait4(int64 pid, uint64 statusPtr, uint64 options,
	uint64 rusagePtr)
{
	pid = (int32)pid;	// Linux's pid_t: the low 32 bits of the register
	if ((options & ~(uint64)(LX_WNOHANG | LX_WUNTRACED | LX_WCONTINUED
			| LX_WNOTHREAD | LX_WALL | LX_WCLONE)) != 0) {
		return -LX_EINVAL;
	}

	uint32 flags = WEXITED;
	if ((options & LX_WNOHANG) != 0)
		flags |= WNOHANG;
	if ((options & LX_WUNTRACED) != 0)
		flags |= WUNTRACED;
	if ((options & LX_WCONTINUED) != 0)
		flags |= WCONTINUED;

	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	uint64 userInfo = renguin_scratch_alloc(&scratch, sizeof(siginfo_t));
	uint64 userUsage = renguin_scratch_alloc(&scratch,
		sizeof(team_usage_info));
	if (userInfo == 0 || userUsage == 0)
		return -LX_EFAULT;

	// R4: inside a PID namespace the pid and group are its numbers; one
	// it has no number for is no child of the caller
	if (renguin_pidns_active() && (pid > 0 || pid < -1)) {
		int32 host = renguin_pid_host((int32)(pid > 0 ? pid : -pid));
		if (host < 0)
			return -LX_ECHILD;
		pid = pid > 0 ? host : -host;
	}

	// pid follows waitpid() conventions on both systems: > 0 one child, -1
	// any child, 0 our process group, < -1 that process group.
	// R7: a tracer also waits for its tracees' stops and ends
	// (wait_traced())
	pid_t child;
	int64 traced = wait_traced(pid, flags, options, &child,
		(siginfo_t*)(addr_t)userInfo, (team_usage_info*)(addr_t)userUsage,
		true);
	if (traced != 0) {
		if (traced < 0)
			return traced;
		int32 status = (int32)(traced >> 32);
		if (statusPtr != 0
			&& renguin_copy_out(statusPtr, &status, sizeof(status)) != B_OK) {
			return -LX_EFAULT;
		}
		if (rusagePtr != 0) {
			int64 rusage[18];
			memset(rusage, 0, sizeof(rusage));
			if (renguin_copy_out(rusagePtr, rusage, sizeof(rusage)) != B_OK)
				return -LX_EFAULT;
		}
		return renguin_pid_view((int32)(traced & 0xffffffff));
	}
	if (child == B_WOULD_BLOCK && (options & LX_WNOHANG) != 0)
		return 0;
	if (child < 0)
		return renguin_encode(child);

	siginfo_t info;
	team_usage_info usage;
	if (user_memcpy(&info, (void*)(addr_t)userInfo, sizeof(info)) != B_OK
		|| user_memcpy(&usage, (void*)(addr_t)userUsage, sizeof(usage))
			!= B_OK) {
		return -LX_EFAULT;
	}

	// Linux wait status encoding (see FreeBSD's bsd_to_linux_wstat()).
	int32 status;
	int linuxSignal = renguin_signal_from_haiku(info.si_status);
	if (linuxSignal == 0)
		linuxSignal = LX_SIGKILL;	// a Haiku-only signal, e.g. SIGKILLTHR
	switch (info.si_code) {
		case CLD_EXITED:
			status = (info.si_status & 0xff) << 8;
			break;
		case CLD_KILLED:
			status = linuxSignal & 0x7f;
			break;
		case CLD_DUMPED:
			status = (linuxSignal & 0x7f) | 0x80;
			break;
		case CLD_STOPPED:
			status = ((linuxSignal & 0xff) << 8) | 0x7f;
			break;
		case CLD_CONTINUED:
			status = 0xffff;
			break;
		default:
			status = 0;
			break;
	}

	if (statusPtr != 0
		&& renguin_copy_out(statusPtr, &status, sizeof(status)) != B_OK) {
		return -LX_EFAULT;
	}

	if (rusagePtr != 0) {
		// struct rusage: two timevals, then 14 longs.
		int64 rusage[18];
		memset(rusage, 0, sizeof(rusage));
		rusage[0] = usage.user_time / 1000000;
		rusage[1] = usage.user_time % 1000000;
		rusage[2] = usage.kernel_time / 1000000;
		rusage[3] = usage.kernel_time % 1000000;
		if (renguin_copy_out(rusagePtr, rusage, sizeof(rusage)) != B_OK)
			return -LX_EFAULT;
	}

	// R4: the child as the caller's namespace numbers it; a waited-for
	// child's numbers go
	int32 childView = renguin_pid_view(child);
	if (info.si_code == CLD_EXITED || info.si_code == CLD_KILLED
		|| info.si_code == CLD_DUMPED) {
		renguin_pidns_reaped(child);
	}
	return childView;
}


/*!	waitid() (glibc's posix_spawn and waitid(), Python's subprocess):
	the same wait as wait4(), with the result as a Linux siginfo.
*/
int64
renguin_sys_waitid(int idType, int64 id, uint64 infoPtr, uint64 options,
	uint64 rusagePtr)
{
	enum { LX_P_ALL = 0, LX_P_PID = 1, LX_P_PGID = 2, LX_P_PIDFD = 3 };
	enum {
		LX_WEXITED = 0x04, LX_WSTOPPED = 0x02, LX_WNOWAIT = 0x01000000
	};
	if ((options & ~(uint64)(LX_WNOHANG | LX_WSTOPPED | LX_WEXITED
			| LX_WCONTINUED | LX_WNOWAIT | LX_WNOTHREAD | LX_WALL
			| LX_WCLONE)) != 0
		|| (options & (LX_WEXITED | LX_WSTOPPED | LX_WCONTINUED)) == 0) {
		return -LX_EINVAL;
	}

	thread_id child;
	bool nonBlocking = false;
	switch (idType) {
		case LX_P_ALL:
			child = -1;
			break;
		case LX_P_PID:
		{
			if (id <= 0)
				return -LX_EINVAL;
			// R4: a number of the caller's PID namespace
			int32 host = renguin_pid_host((int32)id);
			if (host < 0)
				return -LX_ECHILD;
			child = (thread_id)host;
			break;
		}
		case LX_P_PGID:
		{
			if (id < 0)
				return -LX_EINVAL;
			int32 host = id == 0 ? 0 : renguin_pid_host((int32)id);
			if (host < 0)
				return -LX_ECHILD;
			child = id == 0 ? 0 : -(thread_id)host;
			break;
		}
		case LX_P_PIDFD:
		{
			// R4: the team a process descriptor refers to; with O_NONBLOCK
			// on it, a child that has not changed state is EAGAIN (5.10)
			if (id < 0 || id > 0x7fffffff)
				return -LX_EBADF;
			team_id team;
			int64 status = renguin_pidfd_wait_target((int)id, &team,
				&nonBlocking);
			if (status != 0)
				return status;
			child = team;
			break;
		}
		default:
			return -LX_EINVAL;
	}
	if (nonBlocking && (options & LX_WNOHANG) == 0)
		options |= LX_WNOHANG;
	else
		nonBlocking = false;

	uint32 flags = 0;
	if ((options & LX_WEXITED) != 0)
		flags |= WEXITED;
	if ((options & LX_WSTOPPED) != 0)
		flags |= WSTOPPED;
	if ((options & LX_WCONTINUED) != 0)
		flags |= WCONTINUED;
	if ((options & LX_WNOHANG) != 0)
		flags |= WNOHANG;
	if ((options & LX_WNOWAIT) != 0)
		flags |= WNOWAIT;

	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	uint64 userInfo = renguin_scratch_alloc(&scratch, sizeof(siginfo_t));
	uint64 userUsage = renguin_scratch_alloc(&scratch,
		sizeof(team_usage_info));
	if (userInfo == 0 || userUsage == 0)
		return -LX_EFAULT;

	// Linux's siginfo layout for SIGCHLD (128 bytes)
	struct {
		int32	signo;
		int32	errnoValue;
		int32	code;
		int32	pad0;
		int32	pid;
		uint32	uid;
		int32	status;
		int32	pad1;
		int64	utime;
		int64	stime;
		uint8	rest[80];
	} linuxInfo;
	static_assert(sizeof(linuxInfo) == 128, "Linux siginfo");
	memset(&linuxInfo, 0, sizeof(linuxInfo));

	// R7: a tracer's tracees too (wait_traced())
	pid_t result;
	bool tracedEnded = false;
	int64 traced = wait_traced(child, flags, options, &result,
		(siginfo_t*)(addr_t)userInfo, (team_usage_info*)(addr_t)userUsage,
		(options & LX_WNOWAIT) == 0, &tracedEnded);
	if (traced < 0)
		return traced;
	if (traced > 0) {
		int32 status = (int32)(traced >> 32);
		linuxInfo.signo = 17;		// SIGCHLD
		linuxInfo.pid = renguin_pid_view((int32)(traced & 0xffffffff));
		if (!tracedEnded) {
			linuxInfo.code = 4;		// CLD_TRAPPED
			linuxInfo.status = (status >> 8) & 0xff;
		} else if ((status & 0x7f) == 0) {
			linuxInfo.code = 1;		// CLD_EXITED
			linuxInfo.status = (status >> 8) & 0xff;
		} else {
			linuxInfo.code = (status & 0x80) != 0 ? 3 : 2;
			linuxInfo.status = status & 0x7f;
		}
		if (infoPtr != 0 && renguin_copy_out(infoPtr, &linuxInfo,
				sizeof(linuxInfo)) != B_OK) {
			return -LX_EFAULT;
		}
		if (rusagePtr != 0) {
			int64 rusage[18];
			memset(rusage, 0, sizeof(rusage));
			if (renguin_copy_out(rusagePtr, rusage, sizeof(rusage)) != B_OK)
				return -LX_EFAULT;
		}
		return 0;
	}
	if (result == B_WOULD_BLOCK && nonBlocking)
		return -LX_EAGAIN;
	if (result == B_WOULD_BLOCK && (options & LX_WNOHANG) != 0) {
		// nothing to report: Linux clears the siginfo (si_pid 0)
		if (infoPtr != 0 && renguin_copy_out(infoPtr, &linuxInfo,
				sizeof(linuxInfo)) != B_OK) {
			return -LX_EFAULT;
		}
		return 0;
	}
	if (result < 0)
		return renguin_encode(result);

	siginfo_t info;
	team_usage_info usage;
	if (user_memcpy(&info, (void*)(addr_t)userInfo, sizeof(info)) != B_OK
		|| user_memcpy(&usage, (void*)(addr_t)userUsage, sizeof(usage))
			!= B_OK) {
		return -LX_EFAULT;
	}

	int linuxSignal = renguin_signal_from_haiku(info.si_status);
	if (linuxSignal == 0)
		linuxSignal = LX_SIGKILL;
	linuxInfo.signo = 17;		// SIGCHLD
	linuxInfo.pid = renguin_pid_view(info.si_pid);
	linuxInfo.uid = renguin_linux_id(info.si_uid);
	linuxInfo.utime = usage.user_time / 10000;		// clock ticks (100 Hz)
	linuxInfo.stime = usage.kernel_time / 10000;
	switch (info.si_code) {
		case CLD_EXITED:
			linuxInfo.code = 1;
			linuxInfo.status = info.si_status & 0xff;
			break;
		case CLD_KILLED:
			linuxInfo.code = 2;
			linuxInfo.status = linuxSignal;
			break;
		case CLD_DUMPED:
			linuxInfo.code = 3;
			linuxInfo.status = linuxSignal;
			break;
		case CLD_STOPPED:
			linuxInfo.code = 5;
			linuxInfo.status = linuxSignal;
			break;
		case CLD_CONTINUED:
			linuxInfo.code = 6;
			linuxInfo.status = 18;		// SIGCONT
			break;
	}
	if (infoPtr != 0 && renguin_copy_out(infoPtr, &linuxInfo,
			sizeof(linuxInfo)) != B_OK) {
		return -LX_EFAULT;
	}

	if (rusagePtr != 0) {
		int64 rusage[18];
		memset(rusage, 0, sizeof(rusage));
		rusage[0] = usage.user_time / 1000000;
		rusage[1] = usage.user_time % 1000000;
		rusage[2] = usage.kernel_time / 1000000;
		rusage[3] = usage.kernel_time % 1000000;
		if (renguin_copy_out(rusagePtr, rusage, sizeof(rusage)) != B_OK)
			return -LX_EFAULT;
	}
	// R4: a waited-for child's numbers go (not with WNOWAIT)
	if ((options & LX_WNOWAIT) == 0 && (info.si_code == CLD_EXITED
			|| info.si_code == CLD_KILLED || info.si_code == CLD_DUMPED)) {
		renguin_pidns_reaped(result);
	}
	return 0;
}


/*!	close_range() (glibc's posix_spawn, Python, systemd-style daemons):
	closes, or with CLOSE_RANGE_CLOEXEC marks close-on-exec, every open
	descriptor from \a first to \a last. CLOSE_RANGE_UNSHARE is accepted:
	a Linux process has its own descriptor table here.
*/
int64
renguin_sys_close_range(uint32 first, uint32 last, uint64 flags)
{
	const uint64 kUnshare = 1 << 1;
	const uint64 kCloseOnExec = 1 << 2;
	if ((flags & ~(kUnshare | kCloseOnExec)) != 0 || first > last)
		return -LX_EINVAL;

	io_context* context = get_current_io_context(false);
	uint32 size;
	{
		ReadLocker locker(context->lock);
		size = context->table_size;
	}
	if (last >= size)
		last = size - 1;
	for (uint32 fd = first; fd <= last && fd < size; fd++) {
		if ((flags & kCloseOnExec) != 0) {
			file_descriptor* descriptor = get_fd(context, fd);
			if (descriptor == NULL)
				continue;
			put_fd(descriptor);
			WriteLocker locker(context->lock);
			fd_set_close_on_exec(context, fd, true);
		} else
			_user_close(fd);
				// EBADF for holes is ignored, as Linux does
	}
	return 0;
}


// #pragma mark - execve


namespace {

//! A kernel-side list of strings (argv or envp) being prepared for exec.
struct StringList {
	StringList()
		:
		strings(NULL), offsets(NULL), count(0), capacity(0), size(0),
		used(0)
	{
	}

	~StringList()
	{
		Clear();
	}

	void Clear()
	{
		free(strings);
		free(offsets);
		strings = NULL;
		offsets = NULL;
		count = capacity = 0;
		size = used = 0;
	}

	void Swap(StringList& other)
	{
		StringList temp;
		memcpy((void*)&temp, (void*)this, sizeof(StringList));
		memcpy((void*)this, (void*)&other, sizeof(StringList));
		memcpy((void*)&other, (void*)&temp, sizeof(StringList));
		memset((void*)&temp, 0, sizeof(StringList));
	}

	status_t Add(const char* string)
	{
		size_t length = strlen(string);
		if (count == capacity) {
			uint32 newCapacity = capacity == 0 ? 32 : capacity * 2;
			if (newCapacity > kMaxArgs)
				return B_TOO_MANY_ARGS;
			size_t* newOffsets = (size_t*)realloc(offsets,
				newCapacity * sizeof(size_t));
			if (newOffsets == NULL)
				return B_NO_MEMORY;
			offsets = newOffsets;
			capacity = newCapacity;
		}
		if (used + length + 1 > size) {
			size_t newSize = size == 0 ? 4096 : size * 2;
			while (used + length + 1 > newSize)
				newSize *= 2;
			if (newSize > MAX_PROCESS_ARGS_SIZE * 2)
				return B_TOO_MANY_ARGS;
			char* newStrings = (char*)realloc(strings, newSize);
			if (newStrings == NULL)
				return B_NO_MEMORY;
			strings = newStrings;
			size = newSize;
		}
		memcpy(strings + used, string, length + 1);
		offsets[count++] = used;
		used += length + 1;
		return B_OK;
	}

	/*!	Copies a NULL-terminated array of user string pointers; with
		\a pointers32 (an i386 program's execve, R13b PR 3) of 32-bit ones,
		zero-extended.
	*/
	status_t AddUserArray(uint64 userArray, char* buffer,
		bool pointers32 = false)
	{
		if (userArray == 0)
			return B_OK;	// Linux accepts NULL argv/envp as empty
		const size_t pointerSize = pointers32 ? sizeof(uint32)
			: sizeof(uint64);
		for (uint32 i = 0; ; i++) {
			uint64 pointer = 0;
			if (renguin_copy_in(&pointer, userArray + i * pointerSize,
					pointerSize) != B_OK) {
				return B_BAD_ADDRESS;
			}
			if (pointer == 0)
				return B_OK;
			if (i >= kMaxArgs)
				return B_TOO_MANY_ARGS;
			ssize_t length = renguin_copy_string_in(buffer, pointer,
				MAX_PROCESS_ARGS_SIZE);
			if (length < 0)
				return length == B_NAME_TOO_LONG ? B_TOO_MANY_ARGS : length;
			status_t status = Add(buffer);
			if (status != B_OK)
				return status;
		}
	}

	const char* At(uint32 index) const
	{
		return strings + offsets[index];
	}

	char*	strings;
	size_t*	offsets;
	uint32	count;
	uint32	capacity;
	size_t	size;
	size_t	used;
};

}	// namespace


/*!	Reads the start of the file at the (absolute) host path. Returns the
	number of bytes read, or an error.
*/
static ssize_t
read_file_start(const char* path, char* buffer, size_t size)
{
	int fd = _kern_open(-1, path, O_RDONLY, 0);
	if (fd < 0)
		return fd;
	ssize_t bytes = _kern_read(fd, 0, buffer, size);
	_kern_close(fd);
	return bytes;
}


/*!	Parses a "#!" line as Linux does (fs/binfmt_script.c): the interpreter is
	the first word, and everything after it, trimmed, is one optional
	argument. \a line must have room for a terminating NUL at \a length.
	Returns false if this is not a usable shebang line.
*/
static bool
parse_shebang(char* line, size_t length, char** _interpreter,
	char** _argument)
{
	if (length < 2 || line[0] != '#' || line[1] != '!')
		return false;
	line[length] = '\0';
	char* end = strchr(line, '\n');
	if (end == NULL && length >= kShebangMax)
		return false;		// line too long: ENOEXEC, as Linux
	if (end != NULL)
		*end = '\0';

	char* p = line + 2;
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p == '\0')
		return false;
	char* interpreter = p;
	while (*p != '\0' && *p != ' ' && *p != '\t')
		p++;
	char* argument = NULL;
	if (*p != '\0') {
		*p++ = '\0';
		while (*p == ' ' || *p == '\t')
			p++;
		if (*p != '\0') {
			argument = p;
			char* last = p + strlen(p) - 1;
			while (last > p
				&& (*last == ' ' || *last == '\t' || *last == '\r')) {
				*last-- = '\0';
			}
		}
	}
	*_interpreter = interpreter;
	*_argument = argument;
	return true;
}


//! Resolves a Linux path (kernel buffer) to an absolute host path.
static status_t
resolve_exec_path(const char* linuxPath, char* hostPath, size_t size,
	bool followLeaf = true)
{
	char* translated = (char*)malloc(B_PATH_NAME_LENGTH);
	if (translated == NULL)
		return B_NO_MEMORY;
	MemoryDeleter translatedDeleter(translated);

	// /proc/self/exe and the like: run what the link points to (busybox
	// re-executes itself this way).
	char procPath[RENGUIN_PROC_PATH_MAX];
	char* procTarget = NULL;
	if (renguin_proc_path(LX_AT_FDCWD, linuxPath, procPath,
			sizeof(procPath))) {
		procTarget = (char*)malloc(B_PATH_NAME_LENGTH);
		if (procTarget == NULL)
			return B_NO_MEMORY;
		int64 length = renguin_proc_readlink(procPath, procTarget,
			B_PATH_NAME_LENGTH - 1);
		if (length < 0 || procTarget[0] != '/') {
			free(procTarget);
			return length == -LX_ENOENT || length >= 0
				? B_ENTRY_NOT_FOUND : B_NOT_ALLOWED;
		}
		procTarget[length] = '\0';
		linuxPath = procTarget;
	}
	MemoryDeleter procTargetDeleter(procTarget);

	const char* path = linuxPath;
	renguin_team* data = renguin_current_team();
	if (linuxPath[0] == '/' && data != NULL && data->have_linux_root
		&& !(strncmp(linuxPath, "/dev", 4) == 0
			&& (linuxPath[4] == '\0' || linuxPath[4] == '/'))
		&& renguin_resolve_in_root(linuxPath,
			followLeaf ? RENGUIN_PATH_FOLLOW_LEAF : 0,
			translated, B_PATH_NAME_LENGTH) == B_OK) {
		path = translated;
	}
	// Relative paths are relative to the program's working directory.
	return vfs_normalize_path(path, hostPath, size, followLeaf, false);
}


static int64
exec_error(status_t status)
{
	return status == B_TOO_MANY_ARGS ? -LX_E2BIG : renguin_encode(status);
}


int64
renguin_sys_execve(uint64 userPath, uint64 userArgv, uint64 userEnvp,
	bool pointers32)
{
	return renguin_execve_common(NULL, userPath, userArgv, userEnvp,
		pointers32, false);
}


/*!	R19: execveat(). A relative path is joined to the Linux path of the
	directory \a dirFD names (as /proc/self/fd/<n> reads it); AT_FDCWD and
	absolute paths are execve()'s. AT_SYMLINK_NOFOLLOW refuses a program
	path that is a symbolic link (ELOOP; checked outside mount namespaces,
	where the walk by vnode decides). AT_EMPTY_PATH with an empty path, the
	fexecve() of a descriptor, is ENOSYS: Haiku cannot name a regular file
	from its descriptor, and exec runs a named file; glibc's fexecve() then
	tries /proc/self/fd/<n>, which ends the same way.
*/
int64
renguin_sys_execveat(int64 dirFD, uint64 userPath, uint64 userArgv,
	uint64 userEnvp, uint64 flags, bool pointers32)
{
	if ((flags & ~(uint64)(LX_AT_EMPTY_PATH | LX_AT_SYMLINK_NOFOLLOW)) != 0)
		return -LX_EINVAL;

	char* path = (char*)malloc(B_PATH_NAME_LENGTH * 2);
	if (path == NULL)
		return -LX_ENOMEM;
	MemoryDeleter pathDeleter(path);
	char* joined = path + B_PATH_NAME_LENGTH;

	ssize_t length = renguin_copy_string_in(path, userPath,
		B_PATH_NAME_LENGTH);
	if (length < 0)
		return renguin_encode(length);
	if (length == 0) {
		if ((flags & LX_AT_EMPTY_PATH) == 0)
			return -LX_ENOENT;
		// batch 20 (LTP execveat01/02, whose probe is execveat(-1, "",
		// NULL, NULL, AT_EMPTY_PATH) and takes ENOSYS for "not supported"):
		// the descriptor is checked first, as on Linux. A bad one is EBADF,
		// the working directory or a directory EACCES (not a program); only
		// the fexecve() of a file stays ENOSYS (above)
		if ((int32)dirFD == LX_AT_FDCWD)
			return -LX_EACCES;
		int pinned = renguin_pin_fd((int)dirFD);
		if (pinned < 0)
			return renguin_encode(pinned);
		struct stat st;
		status_t status = vfs_read_stat(pinned, NULL, false, &st, true);
		_kern_close(pinned);
		if (status != B_OK)
			return renguin_encode(status);
		return S_ISDIR(st.st_mode) ? -LX_EACCES : -LX_ENOSYS;
	}

	const bool noFollow = (flags & LX_AT_SYMLINK_NOFOLLOW) != 0;
	if (path[0] == '/' || (int32)dirFD == LX_AT_FDCWD) {
		return renguin_execve_common(path, 0, userArgv, userEnvp, pointers32,
			noFollow);
	}

	status_t status = renguin_fd_dir_linux_path((int)dirFD, joined,
		B_PATH_NAME_LENGTH);
	if (status != B_OK)
		return status == B_NOT_A_DIRECTORY ? -LX_ENOTDIR : -LX_EBADF;
	size_t dirLength = strlen(joined);
	if (dirLength + 1 + length >= B_PATH_NAME_LENGTH)
		return -LX_ENAMETOOLONG;
	if (dirLength > 1)
		joined[dirLength++] = '/';
	strlcpy(joined + dirLength, path, B_PATH_NAME_LENGTH - dirLength);

	return renguin_execve_common(joined, 0, userArgv, userEnvp, pointers32,
		noFollow);
}


/*!	execve() and (R19) execveat(): with \a kernelPath, the program's Linux
	path comes from the kernel (execveat() joined it), otherwise from
	\a userPath. \a noFollow: execveat()'s AT_SYMLINK_NOFOLLOW, ELOOP when
	the program's path names a symbolic link.
*/
int64
renguin_execve_common(const char* kernelPath, uint64 userPath,
	uint64 userArgv, uint64 userEnvp, bool pointers32, bool noFollow)
{
	// Haiku execs only from the team's main thread (exec_team() returns
	// B_NOT_ALLOWED otherwise, before anything changes). Answer that here,
	// before any work: above all before renguin_exec_keep(), which a
	// second thread must never reach. Its keep and the failure cleanup
	// below would replace and then free the root the main thread recorded
	// for its own exec in progress, and the main thread's new program
	// would run outside the chroot (batch 14 review).
	{
		Thread* current = thread_get_current_thread();
		if (current != current->team->main_thread)
			return renguin_encode(B_NOT_ALLOWED);
	}

	// Kernel buffers: the Linux path, the resolved host path, a string
	// buffer for copying arguments, and the start of the file (+1 for a
	// NUL).
	char* buffers = (char*)malloc(B_PATH_NAME_LENGTH * 2
		+ MAX_PROCESS_ARGS_SIZE + kShebangMax + 1);
	if (buffers == NULL)
		return -LX_ENOMEM;
	MemoryDeleter buffersDeleter(buffers);
	char* linuxPath = buffers;
	char* hostPath = buffers + B_PATH_NAME_LENGTH;
	char* stringBuffer = hostPath + B_PATH_NAME_LENGTH;
	char* fileStart = stringBuffer + MAX_PROCESS_ARGS_SIZE;

	ssize_t length;
	if (kernelPath != NULL) {
		length = strlcpy(linuxPath, kernelPath, B_PATH_NAME_LENGTH);
		if (length >= B_PATH_NAME_LENGTH)
			return -LX_ENAMETOOLONG;
	} else {
		length = renguin_copy_string_in(linuxPath, userPath,
			B_PATH_NAME_LENGTH);
		if (length < 0)
			return renguin_encode(length);
	}
	if (length == 0)
		return -LX_ENOENT;

	StringList argv;
	StringList envp;
	status_t status = argv.AddUserArray(userArgv, stringBuffer, pointers32);
	if (status == B_OK)
		status = envp.AddUserArray(userEnvp, stringBuffer, pointers32);
	if (status != B_OK)
		return exec_error(status);

	// Like Linux since 5.18: an empty argv gets an empty argv[0]. Haiku's
	// exec_team() also needs at least one argument (it stores argv[1...]).
	if (argv.count == 0 && (status = argv.Add("")) != B_OK)
		return exec_error(status);

	// R3a: inside a mount namespace each step is the walk by vnode
	// (mountns.cpp): the program the walk found is the file the kernel
	// loads (renguin_open_executable()), never looked up by name again.
	const bool inNamespace = renguin_ns_active();
	struct vnode* program = NULL;
	uint32 programMountFlags = 0;
	struct ProgramPutter {
		struct vnode** vnode;
		~ProgramPutter() { if (*vnode != NULL) vfs_put_vnode(*vnode); }
	} programPutter = { &program };

	// Find the program, following "#!" interpreters as Linux does
	// (binfmt_script): argv becomes interpreter [argument] path argv[1...].
	// Everything that can fail is checked here, before the point of no
	// return in _user_exec().
	for (int depth = 0; ; depth++) {
		struct stat st;
		ssize_t bytes;
		if (inNamespace) {
			if (program != NULL) {
				vfs_put_vnode(program);
				program = NULL;
			}
			status = renguin_ns_exec_resolve(linuxPath, &program,
				&programMountFlags, hostPath, B_PATH_NAME_LENGTH);
			if (status != B_OK)
				return renguin_encode(status);
			status = vfs_stat_vnode(program, &st);
			if (status != B_OK)
				return renguin_encode(status);
			if (!S_ISREG(st.st_mode) || (st.st_mode & 0111) == 0)
				return -LX_EACCES;
			int fd = renguin_ns_node_fd(program);
			if (fd < 0)
				return renguin_encode(fd);
			bytes = _kern_read(fd, 0, fileStart, kShebangMax);
			_kern_close(fd);
		} else {
			if (noFollow && depth == 0) {
				// execveat(AT_SYMLINK_NOFOLLOW): the leaf itself
				status = resolve_exec_path(linuxPath, hostPath,
					B_PATH_NAME_LENGTH, false);
				if (status != B_OK)
					return renguin_encode(status);
				struct stat linkStat;
				status = vfs_read_stat(-1, hostPath, false, &linkStat, true);
				if (status != B_OK)
					return renguin_encode(status);
				if (S_ISLNK(linkStat.st_mode))
					return -LX_ELOOP;
			}

			status = resolve_exec_path(linuxPath, hostPath,
				B_PATH_NAME_LENGTH);
			if (status != B_OK)
				return renguin_encode(status);

			status = vfs_read_stat(-1, hostPath, true, &st, true);
			if (status != B_OK)
				return renguin_encode(status);
			if (!S_ISREG(st.st_mode) || (st.st_mode & 0111) == 0)
				return -LX_EACCES;

			bytes = read_file_start(hostPath, fileStart, kShebangMax);
		}
		if (bytes < 0)
			return renguin_encode(bytes);
		if (bytes >= 4 && memcmp(fileStart, "\177ELF", 4) == 0)
			break;

		char* interpreter;
		char* argument;
		if (!parse_shebang(fileStart, bytes, &interpreter, &argument))
			return -LX_ENOEXEC;		// shells then run it themselves
		if (depth >= kMaxInterpreterDepth)
			return -LX_ELOOP;

		StringList newArgv;
		status = newArgv.Add(interpreter);
		if (status == B_OK && argument != NULL)
			status = newArgv.Add(argument);
		if (status == B_OK)
			status = newArgv.Add(linuxPath);
		for (uint32 i = 1; status == B_OK && i < argv.count; i++)
			status = newArgv.Add(argv.At(i));
		if (status != B_OK)
			return exec_error(status);
		argv.Swap(newArgv);

		if (strlcpy(linuxPath, interpreter, B_PATH_NAME_LENGTH)
				>= B_PATH_NAME_LENGTH) {
			return -LX_ENAMETOOLONG;
		}
	}

	// batch 17 (R1a, security model section 6.2): a thread with a seccomp
	// mode or no_new_privs may exec only Linux programs: a native one
	// would run outside Renguin, with no filter. Decided on the file the
	// "#!" chain ended at, with the probe the kernel's load uses; the
	// probe repeats it on the file the kernel opens (renguin_probe()), so
	// a file replaced in between is still never started natively.
	// R1c review: a consistent copy with its own chain reference, taken
	// under the team lock that TSYNC writes under (an unlocked, borrowed
	// snapshot could mix two states of another thread's TSYNC, and the
	// record's reference would be taken from it outside the lock). Given
	// up on every return below; on success _user_exec() does not return,
	// so it is given up before.
	renguin_confinement confinement;
	renguin_current_confinement_copy(&confinement);
	struct ConfinementPutter {
		renguin_confinement* confinement;
		~ConfinementPutter() { renguin_confinement_put(confinement); }
	} confinementPutter = { &confinement };
	// inside a namespace, hostPath is the program's absolute namespace path
	// (renguin_ns_exec_resolve()), its name for the kernel and for
	// /proc/self/exe; the file itself is the vnode
	if (renguin_confined(confinement)) {
		int fd = inNamespace ? renguin_ns_node_fd(program)
			: _kern_open(-1, hostPath, O_RDONLY, 0);
		if (fd < 0)
			return renguin_encode(fd);
		uint8 header[FOREIGN_PERSONALITY_HEADER_SIZE];
		ssize_t headerSize = _kern_read(fd, 0, header, sizeof(header));
		bool linuxImage = headerSize > 0
			&& renguin_is_linux_image(fd, header, headerSize,
				thread_get_current_thread()->team);
		_kern_close(fd);
		if (!linuxImage)
			return -LX_EACCES;
	}

	// libroot's flat format (see copy_user_process_args() in team.cpp):
	// argv pointers, NULL, envp pointers, NULL, then the strings. The
	// pointers are user addresses inside the block.
	const uint32 argCount = argv.count;
	const uint32 envCount = envp.count;
	size_t pointerSize = (argCount + envCount + 2) * sizeof(char*);
	size_t flatSize = pointerSize + argv.used + envp.used;
	if (flatSize > MAX_PROCESS_ARGS_SIZE)
		return -LX_E2BIG;
	size_t pathLength = strlen(hostPath) + 1;
	size_t areaSize = PAGE_ALIGN(flatSize + pathLength);

	team_id team = thread_get_current_thread()->team->id;
	void* address = NULL;
	virtual_address_restrictions virtualRestrictions = {};
	virtualRestrictions.address_specification = B_ANY_ADDRESS;
	physical_address_restrictions physicalRestrictions = {};
	area_id area = vm_create_anonymous_area(team, "renguin exec args",
		areaSize, B_NO_LOCK, B_READ_AREA | B_WRITE_AREA, 0, 0,
		&virtualRestrictions, &physicalRestrictions, false, &address);
	if (area < 0)
		return renguin_encode(area);

	addr_t base = (addr_t)address;
	addr_t argStrings = base + pointerSize;
	addr_t envStrings = argStrings + argv.used;
	bool ok = true;
	for (uint32 i = 0; ok && i < argCount + envCount + 2; i++) {
		uint64 pointer = 0;
		if (i < argCount)
			pointer = argStrings + argv.offsets[i];
		else if (i > argCount && i <= argCount + envCount)
			pointer = envStrings + envp.offsets[i - argCount - 1];
		// else: one of the two NULL terminators
		ok = user_memcpy((void*)(base + i * sizeof(char*)), &pointer,
			sizeof(pointer)) == B_OK;
	}
	ok = ok
		&& (argv.used == 0 || user_memcpy((void*)argStrings, argv.strings,
			argv.used) == B_OK)
		&& (envp.used == 0 || user_memcpy((void*)envStrings, envp.strings,
			envp.used) == B_OK)
		&& user_memcpy((void*)(base + flatSize), hostPath, pathLength)
			== B_OK;
	if (!ok) {
		vm_delete_area(team, area, true);
		return -LX_EFAULT;
	}

	renguin_team* data = renguin_current_team();
	mode_t umask = data != NULL ? data->umask : 022;
	// batch 14: a chroot()ed team keeps its root in the new program;
	// without memory for that, execve() fails rather than lose the root.
	// batch 17: the same for the calling thread's confinement.
	// The root is copied under the team lock, which chroot() writes it
	// under, so another thread's chroot() cannot hand over a torn path.
	// (hostPath is free again: the user area has its copy.)
	char* root = hostPath;
	root[0] = '\0';
	// R2: and what the new program's capabilities and IDs are computed
	// from (userns.cpp, renguin_exec_apply_creds())
	renguin_exec_creds creds;
	memset(&creds, 0, sizeof(creds));
	if (data != NULL) {
		uint64 permitted, effective;
		renguin_current_capabilities(&permitted, &effective);
		Team* haikuTeam = thread_get_current_thread()->team;
		{
			TeamLocker teamLocker(haikuTeam);
			creds.effective_uid = haikuTeam->effective_uid;
			creds.effective_gid = haikuTeam->effective_gid;
		}
		MutexLocker locker(data->lock);
		strlcpy(root, data->root, B_PATH_NAME_LENGTH);
		creds.valid = true;
		creds.persona = data->persona;
		creds.oom_score_adj = data->oom_score_adj;
		creds.oom_score_adj_min = data->oom_score_adj_min;
		creds.pdeath_signal = data->pdeath_signal;
		creds.bounding = data->cap_bounding;
		creds.inheritable = data->cap_inheritable;
		creds.permitted = permitted;
		creds.securebits = data->securebits;
		creds.nosuid = (programMountFlags & RENGUIN_MNT_NOSUID) != 0;
		creds.mount_flags = programMountFlags;
	}
	// R3a: the record takes the program's vnode over
	if (renguin_exec_keep(team, root, &confinement, &creds, program)
			!= B_OK) {
		vm_delete_area(team, area, true);
		return -LX_ENOMEM;
	}
	program = NULL;
	renguin_confinement_put(&confinement);

	// _user_exec() does not return on success, so nothing on this stack
	// is destroyed after it. Free the kernel copies first; everything exec
	// needs is in the user area now.
	argv.Clear();
	envp.Clear();
	free(buffersDeleter.Detach());

	// batch 20: exec runs the thread-exit hook (thread_reset_for_exec());
	// the team does not end, so its children's PR_SET_PDEATHSIG stays
	renguin_thread* execThread = (renguin_thread*)
		thread_get_current_thread()->personality_data;
	if (execThread != NULL)
		execThread->in_exec = true;
	status = _user_exec((const char*)(base + flatSize),
		(const char* const*)base, flatSize, argCount, envCount, umask);
	// (read again: a failed exec may have released the old data)
	execThread = (renguin_thread*)
		thread_get_current_thread()->personality_data;
	if (execThread != NULL)
		execThread->in_exec = false;

	// Only reached on failure (the program keeps its own root).
	renguin_exec_keep(team, NULL, NULL);
	vm_delete_area(team, area, true);
	return renguin_encode(status);
}
