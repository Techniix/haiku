/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * Linux threads: clone(CLONE_THREAD), clone3(), set_tid_address(),
 * set_robust_list()/get_robust_list(), thread exit, and CPU affinity.
 *
 * FreeBSD counterparts: sys/compat/linux/linux_fork.c (linux_clone_thread(),
 * linux_clone3(), linux_exit()), linux_futex.c (linux_set_robust_list(),
 * linux_get_robust_list(), release_futexes()) and linux_emul.c
 * (linux_thread_detach(), which clears and wakes child_clear_tid).
 *
 * A Linux thread is a Haiku thread of the same team. It is created the way
 * fork_team() creates a fork()ed child's main thread: thread_create_thread()
 * with a copy of the caller's syscall frame (arch_fork_arg), so the new thread
 * returns from the clone() system call with rax = 0, on the stack and with the
 * thread pointer the caller asked for. libc (glibc's clone()/clone3()
 * wrappers, musl's __clone()) keeps the start function and its argument in
 * registers or on the new stack, both of which the frame copy preserves.
 *
 * The thread's stack belongs to the Linux program (libc mmap()s it), so the
 * Thread is given that stack's bounds and no stack area of its own: Haiku
 * neither allocates nor deletes one.
 */


#include "renguin.h"
#include "linux_defs.h"

#include <stdlib.h>
#include <string.h>

#include <KernelExport.h>
#include <OS.h>

#include <AutoDeleter.h>
#include <Referenceable.h>

#include <arch/x86/arch_thread.h>
#include <arch/x86/arch_thread_types.h>
#include <arch/x86/64/ia32_segments.h>
#include <arch/x86/64/iframe.h>
#include <cpu.h>
#include <kernel.h>
#include <ksignal.h>
#include <smp.h>
#include <team.h>
#include <thread.h>
#include <util/AutoLock.h>
#include <util/ThreadAutoLock.h>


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
#define LX_CLONE_CLEAR_SIGHAND	0x100000000ULL	// clone3() only
#define LX_CLONE_INTO_CGROUP	0x200000000ULL	// clone3() only

// clone3() argument block (include/uapi/linux/sched.h). Versions are told
// apart by size: 64 bytes (VER0), 80 (VER1, set_tid), 88 (VER2, cgroup).
struct linux_clone_args {
	uint64	flags;
	uint64	pidfd;
	uint64	child_tid;
	uint64	parent_tid;
	uint64	exit_signal;
	uint64	stack;
	uint64	stack_size;
	uint64	tls;
	uint64	set_tid;
	uint64	set_tid_size;
	uint64	cgroup;
};
#define LX_CLONE_ARGS_SIZE_VER0	64

// Robust futex list (include/uapi/linux/futex.h).
struct linux_robust_list_head {
	uint64	list;				// struct robust_list* next
	int64	futex_offset;
	uint64	list_op_pending;
};
#define LX_FUTEX_WAITERS		0x80000000
#define LX_FUTEX_OWNER_DIED		0x40000000
#define LX_FUTEX_TID_MASK		0x3fffffff
#define LX_ROBUST_LIST_LIMIT	2048		// ROBUST_LIST_LIMIT

// R16 PR 1: the i386 head (Linux's struct compat_robust_list_head):
// compat_uptr_t list, compat_long_t futex_offset, compat_uptr_t
// list_op_pending
struct linux_robust_list_head32 {
	uint32	list;
	int32	futex_offset;
	uint32	list_op_pending;
};
static_assert(sizeof(linux_robust_list_head32) == 12,
	"the i386 robust list head is 12 bytes");

// The flags of a thread-style clone: what glibc's and musl's pthread_create()
// pass, plus the CLONE_DETACHED and tracing flags Linux ignores. Sharing the
// file system information and descriptors is not optional on Haiku, where all
// threads of a team share them.
static const uint64 kThreadCloneRequired = LX_CLONE_VM | LX_CLONE_FS
	| LX_CLONE_FILES | LX_CLONE_SIGHAND | LX_CLONE_THREAD;
static const uint64 kThreadCloneOptional = LX_CLONE_SYSVSEM | LX_CLONE_SETTLS
	| LX_CLONE_PARENT_SETTID | LX_CLONE_CHILD_CLEARTID | LX_CLONE_CHILD_SETTID
	| LX_CLONE_DETACHED | LX_CLONE_UNTRACED | LX_CLONE_PTRACE;


// #pragma mark - per-thread data


status_t
renguin_team_threads_init(renguin_team* data)
{
	mutex_init(&data->lock, "renguin team");
	data->threads = NULL;
	return B_OK;
}


/*!	R2 (security model section 4.2): Linux's thread_group_empty() for
	unshare(CLONE_NEWUSER) and setns(): the caller is the team's only
	thread, and no clone() is making another (its data is listed, under
	this lock, before the thread exists). The caller holds data->lock.
*/
bool
renguin_team_single_threaded_locked(Team* team, renguin_team* data)
{
	Thread* current = thread_get_current_thread();
	if (team->num_threads != 1)
		return false;
	for (renguin_thread* thread = data->threads; thread != NULL;
			thread = thread->next) {
		if (thread->id != current->id && (thread->id < 0 || thread->starting))
			return false;
	}
	return true;
}


/*!	Frees the data of all of the team's threads. Called when the team stops
	using the personality: it is being deleted (no threads are left) or its
	main thread is executing a new program (the other threads have been
	killed). In the latter case the caller is that main thread, whose pointer
	to its data must not survive.
*/
void
renguin_team_threads_free(renguin_team* data)
{
	Thread* current = thread_get_current_thread();
	if (current != NULL && current->team != NULL
		&& current->team->personality_data == data) {
		current->personality_data = NULL;
	}

	mutex_lock(&data->lock);
	renguin_thread* thread = data->threads;
	data->threads = NULL;
	mutex_destroy(&data->lock);

	while (thread != NULL) {
		renguin_thread* next = thread->next;
		renguin_scratch_free(data, thread, false);
			// PR C (gone already after exec)
		renguin_confinement_put(&thread->confinement);
		free(thread);
		thread = next;
	}
}


/*!	Makes a thread's data and lists it in its team. batch 17 (R1a): data
	made on demand (\a creator false) starts with the confinement the
	thread has had since the team's fork() or exec, its team's initial
	one; a clone()d thread's (\a creator true) is its creator's, the
	calling thread's. R1b: with a reference to the chain. R1c: copied and
	listed under the team's lock, which TSYNC holds while it sets every
	listed thread and the initial confinement (seccomp.cpp, section 3.6):
	a thread made while TSYNC runs either is listed in time to be set, or
	copies a confinement TSYNC has already set.
*/
static renguin_thread*
allocate_thread_data(renguin_team* teamData, thread_id id, bool creator)
{
	renguin_thread* data = (renguin_thread*)calloc(1, sizeof(renguin_thread));
	if (data == NULL)
		return NULL;
	data->id = id;

	MutexLocker locker(teamData->lock);
	if (creator) {
		const renguin_confinement current = renguin_current_confinement();
		renguin_confinement_copy(&data->confinement, &current);
	} else {
		renguin_confinement_copy(&data->confinement,
			&teamData->initial_confinement);
	}
	data->next = teamData->threads;
	teamData->threads = data;
	return data;
}


static void
free_thread_data(renguin_team* teamData, renguin_thread* data)
{
	{
		MutexLocker locker(teamData->lock);
		renguin_thread** link = &teamData->threads;
		while (*link != NULL && *link != data)
			link = &(*link)->next;
		if (*link == NULL) {
			// not ours: the list has already been freed
			return;
		}
		*link = data->next;
	}
	// PR C: the thread's scratch area; no system call of the thread uses
	// it any more (this runs at its exit, or for a thread that never ran),
	// and no other thread ever may (PR #101: the kernel-only window); its
	// slot goes back to the team's window
	renguin_scratch_free(teamData, data, true);
	renguin_confinement_put(&data->confinement);
	free(data);
}


renguin_thread*
renguin_current_thread_data(bool create)
{
	Thread* thread = thread_get_current_thread();
	renguin_thread* data = (renguin_thread*)thread->personality_data;
	if (data != NULL || !create)
		return data;

	renguin_team* teamData = (renguin_team*)thread->team->personality_data;
	if (teamData == NULL)
		return NULL;

	data = allocate_thread_data(teamData, thread->id, false);
	thread->personality_data = data;
	return data;
}


// #pragma mark - thread creation


/*!	clone() of a thread. Mirrors fork_team()'s creation of a child's main
	thread, in the caller's own team. The new Thread gets:
	- a copy of the caller's syscall frame with rax = 0 and the new stack
	  pointer (Linux keeps the caller's if newStack is 0);
	- the thread pointer (FS base) from CLONE_SETTLS, else the caller's, and
	  the caller's GS base, as Linux's copy_thread() does;
	- the caller's signal mask (Linux: inherited);
	- THREAD_FLAGS_FOREIGN_ABI before it first runs, so its system calls come
	  here and Haiku leaves its TLS alone (thread.cpp, enter_userspace()).
	The thread is created suspended; the parent writes the TIDs into the
	shared memory before letting it run, as Linux does before the child can
	be scheduled.
*/
static int64
renguin_create_thread(uint64 flags, uint64 newStack, uint64 parentTid,
	uint64 childTid, uint64 tls)
{
	Thread* parent = thread_get_current_thread();
	Team* team = parent->team;
	renguin_team* teamData = (renguin_team*)team->personality_data;
	if (teamData == NULL)
		return -LX_EINVAL;

	if (newStack != 0 && !IS_USER_ADDRESS((addr_t)newStack))
		return -LX_EINVAL;
	// R13b PR 4: an i386 thread's CLONE_SETTLS names a struct user_desc
	// for one of the new thread's GDT TLS entries (ia32_tls.cpp), read and
	// checked before anything is created
	const bool i386Tls = teamData->ia32 && (flags & LX_CLONE_SETTLS) != 0;
	unsigned tlsSlot = 0;
	uint64 tlsDescriptor = 0;
	if (i386Tls) {
		int64 status = renguin_i386_clone_tls(tls, &tlsSlot, &tlsDescriptor);
		if (status != 0)
			return status;
	} else if ((flags & LX_CLONE_SETTLS) != 0 && tls != 0
		&& !IS_USER_ADDRESS((addr_t)tls)) {
		return -LX_EPERM;
	}

	iframe* frame = x86_get_user_iframe();
	if (frame == NULL)
		return -LX_EINVAL;

	// The per-thread data, listed in the team right away so that it is
	// freed with the team even if the thread is killed before it ever runs.
	// batch 17 (R1a, R1b, R1c): with the creator's seccomp mode,
	// no_new_privs and filter chain (rule 2.5, section 3.6), set before
	// the thread exists, under the lock TSYNC holds.
	renguin_thread* data = allocate_thread_data(teamData, -1, true);
	if (data == NULL)
		return -LX_ENOMEM;
	if ((flags & LX_CLONE_CHILD_CLEARTID) != 0)
		data->clear_child_tid = (addr_t)childTid;
	data->starting = true;
	// The blocked signals Haiku has no number for are inherited like the
	// rest of the mask (which Haiku copies, below).
	renguin_thread* parentData = (renguin_thread*)parent->personality_data;
	if (parentData != NULL)
		data->unmapped_blocked = parentData->unmapped_blocked;

	// The register state the thread starts with. Freed by the new thread in
	// enter_userspace(), or below if it is never started.
	arch_fork_arg* forkArgs = (arch_fork_arg*)malloc(sizeof(arch_fork_arg));
	if (forkArgs == NULL) {
		free_thread_data(teamData, data);
		return -LX_ENOMEM;
	}
	forkArgs->iframe = *frame;
	forkArgs->iframe.ax = 0;
	if (newStack != 0)
		forkArgs->iframe.user_sp = newStack;

	Thread* thread;
	status_t status = Thread::Create(parent->name, thread);
	if (status != B_OK) {
		free(forkArgs);
		free_thread_data(teamData, data);
		return renguin_encode(status);
	}
	BReference<Thread> threadReference(thread, true);
	// R4 review fix round 2: the thread's numbers in its team's PID
	// namespaces, now; a full namespace is EAGAIN, as Linux's alloc_pid()
	status = renguin_pidns_thread_created(team->id, thread->id);
	if (status != B_OK) {
		free(forkArgs);
		free_thread_data(teamData, data);
		return status == B_WOULD_BLOCK ? -LX_EAGAIN : -LX_ENOMEM;
	}
	{
		// R1c: the thread's ID, which Thread::Create() chose, from now on
		// (TSYNC names a thread it cannot set by it)
		MutexLocker locker(teamData->lock);
		data->id = thread->id;
	}

	thread->personality_data = data;
	atomic_or(&thread->flags, THREAD_FLAGS_FOREIGN_ABI);
	thread->user_local_storage = (flags & LX_CLONE_SETTLS) != 0 && !i386Tls
		? (addr_t)tls : parent->user_local_storage;
	thread->arch_info.user_gs_base = parent->arch_info.user_gs_base;
	// R13b PR 4: the caller's GDT TLS entries and FS/GS selectors, as
	// Linux's copy_thread(); then the entry CLONE_SETTLS named
	x86_ia32_copy_segments(thread);
	if (i386Tls)
		x86_ia32_set_tls(thread, tlsSlot, tlsDescriptor);

	// The floating-point state, as Linux's fpu_clone() copies it: the
	// caller's, saved on entry to this system call. The kernel patch loads
	// it on the thread's way to userland (x86_return_to_userland()), so the
	// thread inherits it, including the control state (MXCSR, x87 control
	// word) that C11 says a new thread inherits. The frame must point at the
	// new thread's own buffer, not the caller's: a signal handled before the
	// thread first reaches userland reads it.
	memcpy(thread->arch_info.user_fpu_state, parent->arch_info.user_fpu_state,
		sizeof(thread->arch_info.user_fpu_state));
	forkArgs->iframe.fpu = thread->arch_info.user_fpu_state;

	// Describe the stack libc gave the thread (informational: get_thread_info()
	// and core dumps). A non-zero user_stack_base also keeps
	// thread_create_thread() from allocating a stack area of its own.
	addr_t stackPointer = forkArgs->iframe.user_sp;
	area_info stackArea;
	area_id stackAreaID = area_for((void*)(stackPointer - 1));
	if (stackAreaID >= 0 && get_area_info(stackAreaID, &stackArea) == B_OK) {
		thread->user_stack_base = (addr_t)stackArea.address;
		thread->user_stack_size = stackPointer - (addr_t)stackArea.address;
	} else {
		thread->user_stack_base = ROUNDDOWN(stackPointer - 1, B_PAGE_SIZE);
		thread->user_stack_size = stackPointer - thread->user_stack_base;
	}
	thread->user_stack_area = -1;
	if (thread->user_stack_base == 0)
		thread->user_stack_base = B_PAGE_SIZE;	// never 0, see above

	ThreadCreationAttributes attributes(NULL, parent->name, parent->priority,
		NULL, team->id, thread);
	attributes.forkArgs = forkArgs;
	attributes.signal_mask = parent->sig_block_mask;

	thread_id id = thread_create_thread(attributes, false);
	if (id < 0) {
		renguin_pidns_thread_gone(team->id, thread->id);
		thread->personality_data = NULL;
		free(forkArgs);
		free_thread_data(teamData, data);
		return renguin_encode(id);
	}
	// Both TIDs are in memory shared with the new thread. R4: as the
	// team's PID namespace numbers it.
	int32 tid = renguin_pid_view(id);
	if ((flags & LX_CLONE_PARENT_SETTID) != 0)
		renguin_copy_out(parentTid, &tid, sizeof(tid));
	if ((flags & LX_CLONE_CHILD_SETTID) != 0)
		renguin_copy_out(childTid, &tid, sizeof(tid));

	// R7: a traced caller's tracer may trace the new thread from its start
	// (PTRACE_O_TRACECLONE)
	renguin_ptrace_new_child(id, team->id, flags, true);
	resume_thread(id);
	// review fix round 2: clone() returns the TID as the caller's namespace
	// numbers it (it returned the host's before)
	return tid;
}


/*!	Validates the flags of a thread-style clone(). Returns 0 if they describe
	a thread Renguin can create, a negative Linux errno otherwise.
*/
static int64
check_thread_clone_flags(uint64 flags)
{
	// Linux's own consistency checks (copy_process()).
	if ((flags & LX_CLONE_THREAD) != 0 && (flags & LX_CLONE_SIGHAND) == 0)
		return -LX_EINVAL;
	if ((flags & LX_CLONE_SIGHAND) != 0 && (flags & LX_CLONE_VM) == 0)
		return -LX_EINVAL;

	if ((flags & kThreadCloneRequired) != kThreadCloneRequired
		|| (flags & ~(kThreadCloneRequired | kThreadCloneOptional)) != 0) {
		dprintf("renguin: team %" B_PRId32 ": thread clone flags %#" B_PRIx64
			" not supported\n", thread_get_current_thread()->team->id, flags);
		return -LX_ENOSYS;
	}
	return 0;
}


bool
renguin_is_thread_clone(uint64 flags)
{
	return (flags & (LX_CLONE_THREAD | LX_CLONE_SIGHAND)) != 0
		|| ((flags & LX_CLONE_VM) != 0 && (flags & LX_CLONE_VFORK) == 0);
}


int64
renguin_clone_thread(uint64 flags, uint64 newStack, uint64 parentTid,
	uint64 childTid, uint64 tls)
{
	// The exit signal of a thread is ignored (Linux: CLONE_THREAD children
	// never signal their parent).
	flags &= ~(uint64)LX_CSIGNAL;

	int64 result = check_thread_clone_flags(flags);
	if (result != 0)
		return result;

	return renguin_create_thread(flags, newStack, parentTid, childTid, tls);
}


/*!	clone3(): the clone() arguments in a structure. glibc's pthread_create()
	tries it first and falls back to clone() on ENOSYS.
*/
int64
renguin_sys_clone3(uint64 userArgs, uint64 size)
{
	if (size > B_PAGE_SIZE)
		return -LX_E2BIG;
	if (size < LX_CLONE_ARGS_SIZE_VER0)
		return -LX_EINVAL;

	linux_clone_args args;
	memset(&args, 0, sizeof(args));
	if (renguin_copy_in(&args, userArgs, min_c(size, sizeof(args))) != B_OK)
		return -LX_EFAULT;

	// A larger structure from a newer libc is fine as long as the fields we
	// don't know are zero (Linux: copy_struct_from_user()).
	if (size > sizeof(args)) {
		uint8 extra[64];
		for (uint64 offset = sizeof(args); offset < size;
				offset += sizeof(extra)) {
			size_t chunk = min_c(sizeof(extra), size - offset);
			if (renguin_copy_in(extra, userArgs + offset, chunk) != B_OK)
				return -LX_EFAULT;
			for (size_t i = 0; i < chunk; i++) {
				if (extra[i] != 0)
					return -LX_E2BIG;
			}
		}
	}

	// Linux's clone3_args_valid().
	if ((args.flags & (LX_CLONE_DETACHED | LX_CSIGNAL)) != 0
		|| args.exit_signal > 64
		|| ((args.flags & (LX_CLONE_THREAD | LX_CLONE_PARENT)) != 0
			&& args.exit_signal != 0)
		|| (args.stack == 0) != (args.stack_size == 0)) {
		return -LX_EINVAL;
	}
	if ((args.flags & (LX_CLONE_CLEAR_SIGHAND | LX_CLONE_INTO_CGROUP)) != 0
		|| args.set_tid_size != 0) {
		dprintf("renguin: team %" B_PRId32 ": clone3 flags %#" B_PRIx64
			" not supported\n", thread_get_current_thread()->team->id,
			args.flags);
		return -LX_ENOSYS;
	}

	// The stack is given as base and size; the thread starts at its top.
	uint64 stackTop = 0;
	if (args.stack != 0) {
		stackTop = args.stack + args.stack_size;
		if (stackTop < args.stack)
			return -LX_EINVAL;
	}

	// R2: the namespace flags first (renguin_clone() checks them before
	// it tells a thread from a process)
	// R4: CLONE_PIDFD's descriptor goes to args.pidfd
	if ((args.flags & LX_CLONE_PIDFD) != 0 && args.pidfd == 0)
		return -LX_EFAULT;
	return renguin_clone(args.flags | (args.exit_signal & LX_CSIGNAL),
		stackTop, args.parent_tid, args.child_tid, args.tls, true,
		(args.flags & LX_CLONE_PIDFD) != 0 ? args.pidfd : 0);
}


/*!	Kernel hook: a new thread of a Linux team is about to enter userland for
	the first time (thread.cpp, enter_userspace()). That is either a thread
	created by renguin_create_thread() (set up completely already) or the
	main thread of a fork()ed child, which needs its GS base and the TIDs
	clone() asked for.
*/
void
renguin_thread_entering_userspace(Thread* thread, bool forked)
{
	// R7: a new thread or child traced from its start stops first
	renguin_ptrace_thread_starting(thread);

	renguin_thread* data = (renguin_thread*)thread->personality_data;
	if (data != NULL && data->starting) {
		data->starting = false;
		return;
	}

	renguin_team* teamData = (renguin_team*)thread->team->personality_data;
	if (teamData == NULL || !forked)
		return;

	// The FS base was copied by fork_team(); the GS base is ours to copy.
	// It is loaded on the way to userland (x86_set_tls_context()).
	thread->arch_info.user_gs_base = teamData->fork_gs_base;

	// R3a: a child in a mount namespace (its parent's, or a new one from
	// clone(CLONE_NEWNS)) has that namespace's root as its I/O context's
	// root (defence in depth), before its first instruction
	if (teamData->mntns != NULL)
		renguin_mntns_entered(teamData);

	// glibc passes &THREAD_SELF->tid for CLONE_CHILD_SETTID and relies on it
	// (raise(), pthread_self()->tid).
	if (teamData->fork_set_child_tid != 0) {
		int32 tid = renguin_self_tid(thread);
		renguin_copy_out(teamData->fork_set_child_tid, &tid, sizeof(tid));
		teamData->fork_set_child_tid = 0;
	}

	if (teamData->fork_clear_child_tid != 0
		|| teamData->fork_unmapped_blocked != 0) {
		data = renguin_current_thread_data(true);
		if (data != NULL) {
			data->clear_child_tid = teamData->fork_clear_child_tid;
			data->unmapped_blocked = teamData->fork_unmapped_blocked;
		}
		teamData->fork_clear_child_tid = 0;
		teamData->fork_unmapped_blocked = 0;
	}
}


// #pragma mark - thread exit


/*!	Walks the robust futex list of the exiting thread, as Linux's
	exit_robust_list() does: every lock the thread still owns is marked
	FUTEX_OWNER_DIED and one waiter is woken, so that the next locker gets
	EOWNERDEAD.
*/
static void
release_robust_futex(addr_t entry, int64 offset, int32 tid, team_id team,
	bool pending)
{
	addr_t word = entry + offset;
	if ((word & 3) != 0 || !IS_USER_ADDRESS(word))
		return;

	for (int attempt = 0; attempt < 32; attempt++) {
		uint32 value;
		if (renguin_copy_in(&value, word, sizeof(value)) != B_OK)
			return;

		// The thread died between releasing the lock in userland and waking
		// a waiter: do the wakeup for it (Linux's handle_futex_death()).
		if (pending && value == 0) {
			renguin_futex_wake(team, word, 1);
			return;
		}

		if ((int32)(value & LX_FUTEX_TID_MASK) != tid)
			return;

		uint32 newValue = (value & LX_FUTEX_WAITERS) | LX_FUTEX_OWNER_DIED;
		uint32 oldValue;
		if (renguin_user_atomic_cmpxchg(word, value, newValue, &oldValue)
				!= B_OK) {
			return;
		}
		if (oldValue != value)
			continue;	// changed under us (a waiter set FUTEX_WAITERS)

		if ((value & LX_FUTEX_WAITERS) != 0)
			renguin_futex_wake(team, word, 1);
		return;
	}
}


/*!	R16 PR 1: exit_robust_list() for an i386 head, as Linux's
	compat_exit_robust_list(): the same walk on 32-bit values. Every
	address is zero-extended, and an entry plus the (sign-extended) offset
	is taken modulo 4 GiB, so nothing the walk touches lies outside the
	i386 program's own address range; release_robust_futex() checks the
	user range and the alignment again.
*/
static void
exit_robust_list32(addr_t head, int32 tid, team_id team)
{
	linux_robust_list_head32 list;
	if (renguin_copy_in(&list, head, sizeof(list)) != B_OK)
		return;

	uint32 pending = list.list_op_pending & ~(uint32)1;
	uint32 entry = list.list & ~(uint32)1;
	for (int count = 0; entry != (uint32)head
			&& count < LX_ROBUST_LIST_LIMIT; count++) {
		uint32 next;
		if (renguin_copy_in(&next, entry, sizeof(next)) != B_OK)
			return;
		if (entry != pending) {
			release_robust_futex((uint32)(entry + list.futex_offset), 0, tid,
				team, false);
		}
		entry = next & ~(uint32)1;
	}

	if (pending != 0) {
		release_robust_futex((uint32)(pending + list.futex_offset), 0, tid,
			team, true);
	}
}


static void
exit_robust_list(addr_t head, int32 tid, team_id team)
{
	linux_robust_list_head list;
	if (renguin_copy_in(&list, head, sizeof(list)) != B_OK)
		return;

	// The entry being locked or unlocked when the thread died is handled
	// last, and only if it is not also on the list.
	addr_t pending = list.list_op_pending & ~(uint64)1;

	addr_t entry = list.list & ~(uint64)1;
	for (int count = 0; entry != head && count < LX_ROBUST_LIST_LIMIT;
			count++) {
		uint64 next;
		if (renguin_copy_in(&next, entry, sizeof(next)) != B_OK)
			return;
		if (entry != pending)
			release_robust_futex(entry, list.futex_offset, tid, team, false);
		entry = next & ~(uint64)1;
	}

	if (pending != 0)
		release_robust_futex(pending, list.futex_offset, tid, team, true);
}


/*!	R16 PR 3: the kernel's thread_exiting hook (foreign_personality.h),
	called by thread_exit() in every dying thread of a Linux team, in the
	thread itself and while the team's memory is still there: each thread
	releases its own robust futexes, whether it ends with exit(), with
	exit_group() (Linux's order: the other threads are stopped and each
	releases its own list as it dies, so no thread walks a list another
	thread still changes), or by a fatal signal such as SIGKILL. exit()
	already released the list (renguin_thread_exit() frees the thread's
	data), so then there is nothing left to do here. Exec calls it too
	(thread_reset_for_exec(), as Linux's exec_mm_release()): the list is
	released and cleared while the old program's memory is still there.
*/
/*!	batch 20 (LTP prctl01): PR_SET_PDEATHSIG. The team \a parent ends (its
	main thread exits; Haiku has no process without it): each Linux child
	that asked for a parent-death signal gets it now, before Haiku hands the
	children to the kernel team. Linux sends it when the thread that forked
	the child exits; Renguin sends it when the parent process ends, which is
	the same for a program that forks from its main thread, and what most
	programs that use it mean.

	Lock order: the parent team, then each child (team.cpp: parent ->
	child); the signals are sent with no lock held.
*/
static void
send_parent_death_signals(Team* parent)
{
	struct target {
		team_id	team;
		int		signal;
	};
	int32 capacity = 0;
	{
		TeamLocker locker(parent);
		for (Team* child = parent->children.First(); child != NULL;
				child = parent->children.GetNext(child)) {
			capacity++;
		}
	}
	if (capacity == 0)
		return;
	target* targets = (target*)malloc(capacity * sizeof(target));
	if (targets == NULL)
		return;
	MemoryDeleter targetsDeleter(targets);

	int32 count = 0;
	{
		TeamLocker locker(parent);
		for (Team* child = parent->children.First();
				child != NULL && count < capacity;
				child = parent->children.GetNext(child)) {
			TeamLocker childLocker(child);
			if (!renguin_is_linux_team(child))
				continue;
			renguin_team* childData
				= (renguin_team*)child->personality_data;
			if (childData == NULL || childData->pdeath_signal == 0)
				continue;
			int signal = renguin_signal_to_haiku(childData->pdeath_signal);
			if (signal == 0)
				continue;
			targets[count].team = child->id;
			targets[count].signal = signal;
			count++;
		}
	}
	for (int32 i = 0; i < count; i++) {
		Signal signal(targets[i].signal, SI_USER, B_OK, parent->id);
		send_signal_to_team_id(targets[i].team, signal, 0);
	}
}


void
renguin_thread_exiting(Thread* thread)
{
	renguin_thread* data = (renguin_thread*)thread->personality_data;
	if (thread != thread_get_current_thread())
		return;
	// batch 20: the team ends with its main thread (an exec runs this hook
	// too, and ends nothing)
	if (thread == thread->team->main_thread
		&& (data == NULL || !data->in_exec)) {
		send_parent_death_signals(thread->team);
	}
	if (data == NULL || data->robust_list == 0)
		return;

	addr_t head = data->robust_list;
	data->robust_list = 0;
	// R4: the owner TID in the futex words is the one the team's PID
	// namespace gave the thread
	if (data->robust_list32)
		exit_robust_list32(head, renguin_self_tid(thread), thread->team->id);
	else
		exit_robust_list(head, renguin_self_tid(thread), thread->team->id);
}


/*!	exit(): ends the calling thread. As in Linux's mm_release(), the thread's
	robust futexes are released and, for CLONE_CHILD_CLEARTID or
	set_tid_address(), the TID word is cleared and one waiter woken: that is
	how pthread_join() learns that the thread is gone.

	Haiku ends the whole team when its main thread exits; Linux would keep
	the process alive while other threads run. Programs end with exit_group()
	(libc's exit()), so this only matters for a main thread calling
	pthread_exit().
*/
void
renguin_thread_exit(status_t status)
{
	Thread* thread = thread_get_current_thread();
	renguin_team* teamData = (renguin_team*)thread->team->personality_data;
	renguin_thread* data = (renguin_thread*)thread->personality_data;

	if (data != NULL) {
		if (data->robust_list != 0) {
			// R4: the owner TID in the futex words is the one the team's
			// PID namespace gave the thread
			if (data->robust_list32) {
				exit_robust_list32(data->robust_list,
					renguin_self_tid(thread), thread->team->id);
			} else {
				exit_robust_list(data->robust_list, renguin_self_tid(thread),
					thread->team->id);
			}
		}

		if (data->clear_child_tid != 0) {
			int32 zero = 0;
			if (renguin_copy_out(data->clear_child_tid, &zero, sizeof(zero))
					== B_OK) {
				renguin_futex_wake(thread->team->id, data->clear_child_tid, 1);
			}
		}

		thread->personality_data = NULL;
		if (teamData != NULL)
			free_thread_data(teamData, data);
	}
	// R4: the thread's numbers in PID namespaces go with it
	renguin_pidns_thread_gone(thread->team->id, thread->id);
	// R7: a traced thread's end is reported to its tracer
	renguin_ptrace_thread_exit(thread, status);

	if (thread == thread->team->main_thread) {
		static int32 sLogged = 0;
		if (atomic_add(&sLogged, 1) < 16) {
			dprintf("renguin: team %" B_PRId32 " (%s): the main thread "
				"called exit(%" B_PRId32 ")\n", thread->team->id,
				thread->team->Name(), status);
		}
	}

	_user_exit_thread(status);
}


// #pragma mark - system calls


//! set_tid_address: where to clear the TID and wake a futex on thread exit
//! (glibc and musl point it at the thread descriptor's tid field).
int64
renguin_sys_set_tid_address(uint64 tidptr)
{
	renguin_thread* data = renguin_current_thread_data(true);
	if (data != NULL)
		data->clear_child_tid = (addr_t)tidptr;
	return renguin_self_tid(thread_get_current_thread());
}


int64
renguin_sys_set_robust_list(uint64 head, uint64 length)
{
	// R16 PR 1: an i386 call (311) registers the 12-byte compat head
	renguin_thread* data = renguin_current_thread_data(true);
	if (data == NULL)
		return -LX_ENOMEM;
	const bool is32 = renguin_call_is_i386(data);
	if (length != (is32 ? sizeof(linux_robust_list_head32)
			: sizeof(linux_robust_list_head))) {
		return -LX_EINVAL;
	}
	if (head != 0 && !IS_USER_ADDRESS((addr_t)head))
		return -LX_EFAULT;

	data->robust_list = (addr_t)head;
	data->robust_list32 = is32;
	return 0;
}


int64
renguin_sys_get_robust_list(int64 tid, uint64 headPtr, uint64 lengthPtr)
{
	Thread* current = thread_get_current_thread();
	uint64 head = 0;

	if (tid == 0 || tid == current->id) {
		renguin_thread* data = (renguin_thread*)current->personality_data;
		if (data != NULL)
			head = data->robust_list;
	} else {
		// Only threads of our own team (Linux would allow any process the
		// caller may ptrace).
		renguin_team* teamData = renguin_current_team();
		if (teamData == NULL)
			return -LX_ESRCH;

		bool found = false;
		{
			MutexLocker locker(teamData->lock);
			for (renguin_thread* data = teamData->threads; data != NULL;
					data = data->next) {
				if (data->id == (thread_id)tid) {
					head = data->robust_list;
					found = true;
					break;
				}
			}
		}
		if (!found) {
			Thread* thread = Thread::Get((thread_id)tid);
			if (thread == NULL)
				return -LX_ESRCH;
			bool sameTeam = thread->team == current->team;
			thread->ReleaseReference();
			if (!sameTeam)
				return -LX_EPERM;
		}
	}

	// R16 PR 1: an i386 caller gets a compat_uptr_t and a 32-bit size_t
	if (renguin_call_is_i386((renguin_thread*)current->personality_data)) {
		// R16 PR 3 (#141 review): a head a 64-bit call registered above
		// 4 GiB has no 32-bit value; it is not truncated
		if (head > 0xffffffffULL)
			return -LX_EFAULT;
		uint32 head32 = (uint32)head;
		uint32 length32 = sizeof(linux_robust_list_head32);
		if (renguin_copy_out(headPtr, &head32, sizeof(head32)) != B_OK
			|| renguin_copy_out(lengthPtr, &length32, sizeof(length32))
				!= B_OK) {
			return -LX_EFAULT;
		}
		return 0;
	}
	uint64 length = sizeof(linux_robust_list_head);
	if (renguin_copy_out(headPtr, &head, sizeof(head)) != B_OK
		|| renguin_copy_out(lengthPtr, &length, sizeof(length)) != B_OK) {
		return -LX_EFAULT;
	}
	return 0;
}


// #pragma mark - CPU affinity


/*!	sched_getaffinity: Haiku has no per-thread CPU affinity, so every thread
	may run on every enabled CPU. glibc's and musl's sysconf(_SC_NPROCESSORS_
	ONLN) and get_nprocs() fall back to this, so the CPU count matters. The
	kernel returns the size of the mask it wrote.
*/
int64
renguin_sys_sched_getaffinity(int64 pid, uint64 size, uint64 maskPtr)
{
	if (pid < 0)
		return -LX_ESRCH;
	if (pid != 0) {
		Thread* thread = Thread::Get((thread_id)pid);
		if (thread == NULL)
			return -LX_ESRCH;
		thread->ReleaseReference();
	}

	int32 cpuCount = smp_get_num_cpus();
	// The mask is a whole number of longs (Linux: nr_cpu_ids rounded up).
	size_t needed = ((cpuCount + 63) / 64) * sizeof(uint64);
	if (size < needed || (size & (sizeof(uint64) - 1)) != 0)
		return -LX_EINVAL;

	uint64 mask[4];
	size_t maskSize = min_c(needed, sizeof(mask));
	memset(mask, 0, sizeof(mask));
	for (int32 i = 0; i < cpuCount && i < (int32)(sizeof(mask) * 8); i++) {
		if (gCPU[i].disabled)
			continue;
		mask[i / 64] |= (uint64)1 << (i % 64);
	}

	if (renguin_copy_out(maskPtr, mask, maskSize) != B_OK)
		return -LX_EFAULT;
	return maskSize;
}


//! sched_setaffinity: accepted if the mask allows at least one CPU; Haiku
//! threads cannot be pinned, so it has no effect.
int64
renguin_sys_sched_setaffinity(int64 pid, uint64 size, uint64 maskPtr)
{
	if (pid < 0)
		return -LX_ESRCH;
	if (pid != 0) {
		Thread* thread = Thread::Get((thread_id)pid);
		if (thread == NULL)
			return -LX_ESRCH;
		thread->ReleaseReference();
	}

	uint64 mask[4];
	memset(mask, 0, sizeof(mask));
	size_t copySize = min_c(size, sizeof(mask));
	if (renguin_copy_in(mask, maskPtr, copySize) != B_OK)
		return -LX_EFAULT;

	int32 cpuCount = min_c(smp_get_num_cpus(), (int32)(sizeof(mask) * 8));
	for (int32 i = 0; i < cpuCount; i++) {
		if ((mask[i / 64] & ((uint64)1 << (i % 64))) != 0)
			return 0;
	}
	return -LX_EINVAL;
}


int64
renguin_sys_getcpu(uint64 cpuPtr, uint64 nodePtr, uint64 cache)
{
	(void)cache;
	uint32 cpu = smp_get_current_cpu();
	uint32 node = 0;
	if (cpuPtr != 0 && renguin_copy_out(cpuPtr, &cpu, sizeof(cpu)) != B_OK)
		return -LX_EFAULT;
	if (nodePtr != 0 && renguin_copy_out(nodePtr, &node, sizeof(node)) != B_OK)
		return -LX_EFAULT;
	return 0;
}


/*!	membarrier(2). musl's dynamic loader issues MEMBARRIER_CMD_PRIVATE_
	EXPEDITED whenever dlopen() installs new TLS while other threads run
	(Chromium does at start-up); when the call fails, musl emulates it by
	signalling every other thread and waiting for each one, which is slow
	and depends on all of them being able to take a signal at once. Here
	every command is one full barrier on every CPU (an inter-processor
	call; returning from it serializes the CPU, which is also what the
	SYNC_CORE commands promise). That is stronger than Linux's private
	commands, which only interrupt CPUs running the caller's threads. The
	REGISTER commands have nothing to set up and succeed. The cpu argument
	(MEMBARRIER_CMD_FLAG_CPU, Linux 6.0 RSEQ commands) is not supported.
*/
enum {
	LX_MEMBARRIER_CMD_QUERY								= 0,
	LX_MEMBARRIER_CMD_GLOBAL							= 1 << 0,
	LX_MEMBARRIER_CMD_GLOBAL_EXPEDITED					= 1 << 1,
	LX_MEMBARRIER_CMD_REGISTER_GLOBAL_EXPEDITED			= 1 << 2,
	LX_MEMBARRIER_CMD_PRIVATE_EXPEDITED					= 1 << 3,
	LX_MEMBARRIER_CMD_REGISTER_PRIVATE_EXPEDITED		= 1 << 4,
	LX_MEMBARRIER_CMD_PRIVATE_EXPEDITED_SYNC_CORE		= 1 << 5,
	LX_MEMBARRIER_CMD_REGISTER_PRIVATE_EXPEDITED_SYNC_CORE = 1 << 6,
};

static const int64 kMembarrierSupported = LX_MEMBARRIER_CMD_GLOBAL
	| LX_MEMBARRIER_CMD_GLOBAL_EXPEDITED
	| LX_MEMBARRIER_CMD_REGISTER_GLOBAL_EXPEDITED
	| LX_MEMBARRIER_CMD_PRIVATE_EXPEDITED
	| LX_MEMBARRIER_CMD_REGISTER_PRIVATE_EXPEDITED
	| LX_MEMBARRIER_CMD_PRIVATE_EXPEDITED_SYNC_CORE
	| LX_MEMBARRIER_CMD_REGISTER_PRIVATE_EXPEDITED_SYNC_CORE;


static void
membarrier_on_cpu(void* /*cookie*/, int /*cpu*/)
{
	memory_full_barrier();
}


int64
renguin_sys_membarrier(int64 command, uint32 flags, int64 cpu)
{
	(void)cpu;
	if (flags != 0)
		return -LX_EINVAL;
	if (command == LX_MEMBARRIER_CMD_QUERY)
		return kMembarrierSupported;
	// exactly one supported command bit
	if (command < 0 || (command & (command - 1)) != 0
		|| (command & kMembarrierSupported) == 0) {
		return -LX_EINVAL;
	}
	switch (command) {
		case LX_MEMBARRIER_CMD_REGISTER_GLOBAL_EXPEDITED:
		case LX_MEMBARRIER_CMD_REGISTER_PRIVATE_EXPEDITED:
		case LX_MEMBARRIER_CMD_REGISTER_PRIVATE_EXPEDITED_SYNC_CORE:
			return 0;
	}
	call_all_cpus_sync(&membarrier_on_cpu, NULL);
	return 0;
}
