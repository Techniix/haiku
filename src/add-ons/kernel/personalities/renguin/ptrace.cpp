/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * ptrace() for Linux programs (batch 17, R7; docs/design/renguin-completion.md
 * and docs/design/renguin-security-model.md section 4.7): a Linux tracer
 * (gdb, strace) traces Linux tracees.
 *
 * Model. A tracee is a thread (Linux's task); a tracer is a team. A stopped
 * tracee waits in the kernel, in its own thread, on its record's condition
 * variable, with its user iframe in place: the tracer reads and writes the
 * registers there (the FPU state is in Thread::arch_info.user_fpu_state,
 * where the foreign system call entry and the interrupt entry save it), and
 * the tracee leaves the stop only under the lock the tracer holds while it
 * does so. Memory goes through the target team's address space
 * (vm_team_memory_access(), src/system/kernel/vm/process_vm.cpp), never
 * through the tracer's, and never reaches an area the kernel keeps for
 * itself (B_KERNEL_AREA: the scratch areas). Every access names the image
 * (exec generation) its permission check was for.
 *
 * Stops (Linux's names):
 *  - signal-delivery-stop: the kernel's signal_delivery hook
 *    (handle_signals(), foreign_personality.h) offers every signal a
 *    tracee dequeues; the tracer suppresses, passes or replaces it. A
 *    breakpoint (int3) and a single step arrive this way, as SIGTRAP.
 *  - group-stop: a stop signal the tracer passes on, with its default
 *    action, stops the tracee for the tracer (PTRACE_EVENT_STOP when
 *    seized), and PTRACE_LISTEN waits there for SIGCONT.
 *  - syscall-enter/exit-stop: renguin_syscall() (PTRACE_SYSCALL), and
 *    PTRACE_EVENT_SECCOMP for a seccomp filter's SECCOMP_RET_TRACE.
 *  - event stops: fork, vfork, clone (the new child is attached to the same
 *    tracer and starts stopped), exec, exit, PTRACE_INTERRUPT.
 * The tracer's wait4()/waitid() report the stops (exec.cpp), with Linux's
 * status encoding; a tracee that ends is reported to a tracer that is not
 * its parent too.
 *
 * Who may trace whom: renguin_ptrace_may_access(), the one check for
 * ATTACH, SEIZE, /proc/<pid>/mem, pidfd_getfd() and process_vm_*()
 * (Linux's __ptrace_may_access() with Yama's ptrace_scope 1).
 *
 * Reuse (M-6): FreeBSD's Linuxulator, sys/compat/linux/linux_ptrace.c
 * (BSD-2-Clause, 2017, Edward Tomasz Napierala), is the model for mapping
 * Linux's requests onto a native interface: the request switch, the signal
 * check of the resuming requests (map_signum()), the wait status built
 * from the stop's kind (linux_ptrace_status()) and the regset conversion.
 * No code was copied: it drives FreeBSD's kern_ptrace(), which Haiku does
 * not have; Haiku's own debugger interface is a port protocol for a native
 * debugger team (user_debugger.cpp), whose stop and continue model this
 * follows inside the kernel. The constants and structures are Linux's ABI.
 */


#include "renguin.h"
#include "linux_defs.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <KernelExport.h>

#include <arch/x86/arch_thread.h>
#include <arch/x86/arch_user_debugger.h>
#include <arch/x86/64/descriptors.h>
#include <arch/x86/64/ia32_segments.h>
#include <arch/x86/64/iframe.h>
#include <condition_variable.h>
#include <fs/fd.h>
#include <kernel.h>
#include <ksignal.h>
#include <process_vm.h>
#include <team.h>
#include <thread.h>
#include <util/AutoLock.h>
#include <util/ThreadAutoLock.h>
#include <vm/vm.h>


// requests
#define PT_TRACEME				0
#define PT_PEEKTEXT				1
#define PT_PEEKDATA				2
#define PT_PEEKUSER				3
#define PT_POKETEXT				4
#define PT_POKEDATA				5
#define PT_POKEUSER				6
#define PT_CONT					7
#define PT_KILL					8
#define PT_SINGLESTEP			9
#define PT_GETREGS				12
#define PT_SETREGS				13
#define PT_GETFPREGS			14
#define PT_SETFPREGS			15
#define PT_ATTACH				16
#define PT_DETACH				17
#define PT_SYSCALL				24
#define PT_GET_THREAD_AREA		25
#define PT_SET_THREAD_AREA		26
#define PT_ARCH_PRCTL			30
#define PT_SETOPTIONS			0x4200
#define PT_GETEVENTMSG			0x4201
#define PT_GETSIGINFO			0x4202
#define PT_SETSIGINFO			0x4203
#define PT_GETREGSET			0x4204
#define PT_SETREGSET			0x4205
#define PT_SEIZE				0x4206
#define PT_INTERRUPT			0x4207
#define PT_LISTEN				0x4208
#define PT_GET_SYSCALL_INFO		0x420e

// options
#define PT_O_TRACESYSGOOD		0x01
#define PT_O_TRACEFORK			0x02
#define PT_O_TRACEVFORK			0x04
#define PT_O_TRACECLONE			0x08
#define PT_O_TRACEEXEC			0x10
#define PT_O_TRACEVFORKDONE		0x20
#define PT_O_TRACEEXIT			0x40
#define PT_O_TRACESECCOMP		0x80
#define PT_O_EXITKILL			0x100000
#define PT_O_SUSPEND_SECCOMP	0x200000
#define PT_O_MASK				(0xff | PT_O_EXITKILL)
	// SUSPEND_SECCOMP needs CAP_SYS_ADMIN in the first user namespace
	// and checkpoint/restore support: refused (EINVAL, as a kernel
	// without CONFIG_CHECKPOINT_RESTORE)

// events
#define PT_EVENT_FORK			1
#define PT_EVENT_VFORK			2
#define PT_EVENT_CLONE			3
#define PT_EVENT_EXEC			4
#define PT_EVENT_VFORK_DONE		5
#define PT_EVENT_EXIT			6
#define PT_EVENT_SECCOMP		7
#define PT_EVENT_STOP			128

// regsets (NT_*)
#define PT_NT_PRSTATUS			1
#define PT_NT_PRFPREG			2
#define PT_NT_X86_XSTATE		0x202
#define PT_NT_PRXFPREG			0x46e58257	// i386 tracees: the FXSAVE image

// PTRACE_ARCH_PRCTL codes
#define PT_ARCH_SET_GS			0x1001
#define PT_ARCH_SET_FS			0x1002
#define PT_ARCH_GET_FS			0x1003
#define PT_ARCH_GET_GS			0x1004

#define LX_CAP_SYS_PTRACE_		19
#define LX_ECHILD_				10
#define LX_EAGAIN_				11
#define LX_ENODEV_				19

// struct user (x86-64): the registers, then (at 848) u_debugreg[8]
static const size_t kUserRegsSize = 27 * 8;
static const size_t kUserDebugRegs = 848;
static const size_t kUserSize = 912;

static const size_t kFXSaveSize = 512;
static const size_t kXSaveHeaderOffset = 512;
static const size_t kXStateAVXOffset = 576;
static const size_t kXStateAVXSize = 256;
static const size_t kXCR0Offset = 464;		// sw_reserved[0]: the enabled mask

// Linux's user-visible segment selectors (the 64-bit __USER_CS and
// __USER_DS): debuggers tell a 64-bit tracee from a 32-bit one by its CS
// (gdb: 0x23 is a 32-bit process), and Haiku's own user CS is 0x23
static const uint64 kLinuxUserCS = 0x33;
static const uint64 kLinuxUserSS = 0x2b;

// R13b PR 5: an i386 tracee's registers. A 64-bit tracer sees them through
// the x86-64 struct user_regs_struct (PTRACE_GETREGS, PEEKUSER) with the
// 32-bit values zero-extended, and through the i386 one
// (PTRACE_GETREGSET NT_PRSTATUS, 68 bytes), as Linux shows a compat
// tracee. The segment selectors are Linux's: __USER32_CS (0x23) and
// __USER_DS (0x2b) for the fixed ones Haiku numbers USER32_CODE_SELECTOR
// and USER_DATA_SELECTOR; a GDT TLS entry's (12-14, as on x86-64 Linux)
// and an LDT entry's as they are.
static const uint64 kLinuxUser32CS = 0x23;
// the i386 struct user_i387_struct (PTRACE_GETREGSET NT_PRFPREG): the
// FSAVE image without its status word and magic
static const size_t kI386FsaveSize = 108;

struct i386_user_regs {
	uint32	ebx, ecx, edx, esi, edi, ebp, eax;
	uint32	xds, xes, xfs, xgs, orig_eax, eip, xcs, eflags, esp, xss;
};
static_assert(sizeof(i386_user_regs) == 68, "i386 struct user_regs_struct");

extern bool gHasXsave;
extern uint64 gXsaveMask;


enum {
	STATE_RUNNING = 0,
	STATE_STOPPED,
	STATE_DEAD
};

enum {
	STOP_SIGNAL = 1,		// signal-delivery-stop
	STOP_GROUP,				// group-stop
	STOP_SYSCALL_ENTRY,
	STOP_SYSCALL_EXIT,
	STOP_EVENT
};

enum {
	RESUME_NONE = 0,
	RESUME_CONT,
	RESUME_SYSCALL,
	RESUME_SINGLESTEP,
	RESUME_LISTEN,
	RESUME_DETACH
};


struct tracee {
	tracee*				next;
	thread_id			tid;
	team_id				team;
	team_id				tracer;
	uint32				options;
	bool				seized;
	bool				tracer_is_parent;	// the tracer is the team's parent:
											// its end is reported natively
	int32				state;
	int32				stop;			// STOP_*, while stopped
	int32				status;			// Linux wait status of the stop or
										// the end
	bool				reported;		// waited for
	bool				listening;		// PTRACE_LISTEN in a group-stop
	Thread*				thread;			// while stopped
	iframe*				frame;			// while stopped
	uint8				siginfo[128];
	bool				has_siginfo;
	uint64				event_msg;
	bool				event_msg_pid;	// the message is a host thread ID
	int32				resume;			// RESUME_*, set by the tracer
	int32				resume_signal;	// Linux number
	bool				syscall_trace;	// PTRACE_SYSCALL
	bool				single_step;	// TF set by PTRACE_SINGLESTEP
	int32				interrupt;		// a stop to make at the next
										// signal check (Linux signal:
										// SIGTRAP for INTERRUPT, SIGSTOP
										// for a new child of a seized one)
	bool				exec_pending;	// an exec to report
	thread_id			exec_former;	// its PTRACE_EVENT_EXEC message
	int32				pending_event;	// an event to report at the end of
	uint64				pending_msg;	// the current system call
	uint64				fork_flags;		// clone()'s flags, for the fork
										// hook (renguin_ptrace_fork_flags())
	bool				vfork_done;		// then PTRACE_EVENT_VFORK_DONE
	int32				inject_signal;	// a signal the tracer passed on as
										// a new one: no stop for it (Haiku
										// number)
	int32				syscall_op;		// PTRACE_GET_SYSCALL_INFO's op
	uint64				syscall_nr;
	uint64				seccomp_data;
	uint64				debugreg[8];
	bool				ia32;			// R13b PR 5: an i386 thread (its
										// team's image), while stopped
	ia32_selectors		selectors;		// its DS, ES, FS and GS then
	bool				selectors_changed;	// by the tracer: the tracee
										// loads them when it resumes
	ConditionVariable	condition;
};


struct ptracer_grant {
	ptracer_grant*		next;
	team_id				team;			// PR_SET_PTRACER of this team
	team_id				ptracer;		// -1: any
};


static mutex sLock = MUTEX_INITIALIZER("renguin ptrace");
static ConditionVariable sDetached;	// a record left by PTRACE_DETACH went

// PR #103 review (finding 3), Linux's cred_guard_mutex: an exec holds its
// team's lock from the decision whether the team is traced through the
// commit of its credentials and data; ATTACH, SEIZE and TRACEME hold the
// target's around the check and the record. Striped by team ID (the lock
// must outlive the team's data, which an exec replaces).
static const int32 kCredLocks = 32;
static mutex sCredLocks[kCredLocks];
static tracee* sTracees;
static ptracer_grant* sGrants;
static int32 sTraceeCount;		// records of any kind: the hooks' fast path

// PR #103 review (finding 9): the thread IDs that have a record, so that a
// Linux system call of a thread that is not traced takes no lock while some
// other thread is. Open addressing; written under sLock, read without it.
// 0 is a free slot, -1 a freed one. Past kTracedFill IDs the set is not
// kept any more (sTracedOverflow): every hook then takes the lock, until
// the last record goes.
static const int32 kTracedSlots = 512;
static const int32 kTracedFill = 384;
static int32 sTracedTids[kTracedSlots];
static int32 sTracedUsed;
static int32 sTracedOverflow;
static bool sRestricted = true;	// Yama's ptrace_scope 1 (switch
								// "ptrace_restricted"); 0 when off


//! A record for diagnosing tracers (capped, as the other Renguin logs)
static void
ptrace_log(const char* format, ...)
{
	static int32 sLogged = 0;
	if (atomic_add(&sLogged, 1) >= 64)
		return;
	char line[160];
	va_list args;
	va_start(args, format);
	vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	dprintf("renguin: ptrace: %s\n", line);
}


// #pragma mark - records


static inline uint32
traced_slot(thread_id tid)
{
	return ((uint32)tid * 2654435761u) % kTracedSlots;
}


//! Whether \a tid may have a record (false: certainly none). No lock.
static bool
maybe_traced(thread_id tid)
{
	if (atomic_get(&sTraceeCount) == 0)
		return false;
	if (atomic_get(&sTracedOverflow) != 0)
		return true;
	uint32 slot = traced_slot(tid);
	for (int32 i = 0; i < kTracedSlots; i++) {
		int32 value = atomic_get(&sTracedTids[slot]);
		if (value == tid)
			return true;
		if (value == 0)
			return false;
		slot = (slot + 1) % kTracedSlots;
	}
	return true;
}


/*!	Puts \a tid into the set; false when the set is full. sTracedUsed
	counts the slots in use, IDs and freed ones (-1): a freed slot taken
	again is not counted again.
*/
static bool
traced_insert_locked(thread_id tid)
{
	uint32 slot = traced_slot(tid);
	int32 freed = -1;
	for (int32 i = 0; i < kTracedSlots; i++) {
		int32 value = sTracedTids[slot];
		if (value == tid)
			return true;
		if (value == -1 && freed < 0)
			freed = slot;
		if (value == 0)
			break;
		slot = (slot + 1) % kTracedSlots;
	}
	if (freed >= 0) {
		atomic_set(&sTracedTids[freed], tid);
		return true;
	}
	if (sTracedUsed >= kTracedFill)
		return false;
	atomic_set(&sTracedTids[slot], tid);
	sTracedUsed++;
	return true;
}


/*!	A set whose slots are used up (mostly freed ones) is made again from the
	records. Hooks take the lock meanwhile (sTracedOverflow); one that
	looked before that may miss a stop of a thread traced at that moment.
	Too many records: the set stays dropped until there are fewer.
*/
static void
traced_rebuild_locked()
{
	atomic_set(&sTracedOverflow, 1);
	int32 records = 0;
	for (tracee* t = sTracees; t != NULL; t = t->next)
		records++;
	if (records >= kTracedFill / 2)
		return;
	memset(sTracedTids, 0, sizeof(sTracedTids));
	sTracedUsed = 0;
	for (tracee* t = sTracees; t != NULL; t = t->next)
		traced_insert_locked(t->tid);
	atomic_set(&sTracedOverflow, 0);
}


static void
traced_add_locked(thread_id tid)
{
	if (sTracedOverflow != 0) {
		// dropped while there were many records: back once there are few
		if (atomic_get(&sTraceeCount) < kTracedFill / 2)
			traced_rebuild_locked();
		return;
	}
	if (!traced_insert_locked(tid))
		traced_rebuild_locked();
}


static void
traced_remove_locked(thread_id tid)
{
	uint32 slot = traced_slot(tid);
	for (int32 i = 0; i < kTracedSlots; i++) {
		int32 value = sTracedTids[slot];
		if (value == tid) {
			atomic_set(&sTracedTids[slot], -1);
			return;
		}
		if (value == 0)
			return;
		slot = (slot + 1) % kTracedSlots;
	}
}


static tracee*
find_locked(thread_id tid)
{
	for (tracee* t = sTracees; t != NULL; t = t->next) {
		if (t->tid == tid && t->state != STATE_DEAD)
			return t;
	}
	return NULL;
}


static tracee*
create_locked(thread_id tid, team_id team, team_id tracer, uint32 options,
	bool seized, bool tracerIsParent)
{
	tracee* t = (tracee*)calloc(1, sizeof(tracee));
	if (t == NULL)
		return NULL;
	t->tid = tid;
	t->team = team;
	t->tracer = tracer;
	t->options = options;
	t->seized = seized;
	t->tracer_is_parent = tracerIsParent;
	t->state = STATE_RUNNING;
	t->condition.Init(t, "ptrace stop");
	t->next = sTracees;
	sTracees = t;
	atomic_add(&sTraceeCount, 1);
	traced_add_locked(tid);
	return t;
}


static void
remove_locked(tracee* t)
{
	tracee** link = &sTracees;
	while (*link != NULL && *link != t)
		link = &(*link)->next;
	if (*link == NULL)
		return;
	*link = t->next;
	thread_id tid = t->tid;
	free(t);
	if (atomic_add(&sTraceeCount, -1) == 1) {
		// the last record: the set starts over
		memset(sTracedTids, 0, sizeof(sTracedTids));
		sTracedUsed = 0;
		atomic_set(&sTracedOverflow, 0);
		return;
	}
	for (tracee* other = sTracees; other != NULL; other = other->next) {
		if (other->tid == tid)
			return;
	}
	traced_remove_locked(tid);
}


//! Wakes the tracer's wait4()/waitid() and sends it SIGCHLD, as Linux's
//! do_notify_parent_cldstop() (not when it ignores SIGCHLD or has
//! SA_NOCLDSTOP), or with \a ended (CLD_EXITED/KILLED/DUMPED) none: the
//! team's own end already notified its parent.
static void
notify_tracer(team_id tracerID, thread_id tid, int32 status, bool ended)
{
	Team* tracer = Team::Get(tracerID);
	if (tracer == NULL)
		return;
	BReference<Team> reference(tracer, true);
	if (!ended) {
		bool send;
		{
			TeamLocker teamLocker(tracer);
			struct sigaction& action = tracer->SignalActionFor(SIGCHLD);
			send = action.sa_handler != SIG_IGN
				&& (action.sa_flags & SA_NOCLDSTOP) == 0;
		}
		if (send) {
			Signal signal(SIGCHLD, CLD_TRAPPED, B_OK, tid);
			signal.SetStatus(renguin_signal_to_haiku((status >> 8) & 0x7f));
			send_signal_to_team(tracer, signal, 0);
		}
	}
	tracer->dead_children.condition_variable.NotifyAll();
}


//! Haiku's signal for a Linux one, 0 for none (or 0)
static int
haiku_signal(int linuxSignal)
{
	return linuxSignal > 0 ? renguin_signal_to_haiku(linuxSignal) : 0;
}


static void
send_to_thread(thread_id tid, int haikuSignal, int32 code)
{
	if (haikuSignal <= 0)
		return;
	Thread* thread = Thread::Get(tid);
	if (thread == NULL)
		return;
	BReference<Thread> reference(thread, true);
	Signal signal(haikuSignal, code, B_OK,
		thread_get_current_thread()->team->id);
	send_signal_to_thread(thread, signal, 0);
}


// #pragma mark - the stop


/*!	Stops the calling thread for its tracer: the stop's kind, its wait
	status, its siginfo (or NULL) and event message. Returns the Linux
	signal the tracer resumed with, or -1 when the thread was not traced
	(any more) or is being killed (SIGKILL ends the stop). The caller holds
	no lock; \a frame is the thread's user iframe.
*/
static int
ptrace_stop(int32 kind, int32 status, const void* siginfo, uint64 message,
	bool messageIsPid, iframe* frame)
{
	Thread* thread = thread_get_current_thread();
	team_id tracerID;
	{
		MutexLocker locker(sLock);
		tracee* t = find_locked(thread->id);
		if (t == NULL)
			return -1;
		t->state = STATE_STOPPED;
		t->stop = kind;
		t->status = status;
		t->reported = false;
		t->listening = false;
		t->thread = thread;
		t->frame = frame;
		t->has_siginfo = siginfo != NULL;
		if (siginfo != NULL)
			memcpy(t->siginfo, siginfo, sizeof(t->siginfo));
		t->event_msg = message;
		t->event_msg_pid = messageIsPid;
		t->resume = RESUME_NONE;
		t->resume_signal = 0;
		// R13b PR 5: an i386 thread's data segment selectors, as they are
		// now (the tracer reads and writes these; the thread loads them
		// again itself when it resumes)
		{
			const renguin_team* teamData
				= (const renguin_team*)thread->team->personality_data;
			t->ia32 = teamData != NULL && teamData->ia32
				&& thread->arch_info.ia32_segments != 0;
			t->selectors_changed = false;
			if (t->ia32)
				x86_ia32_get_selectors(&t->selectors);
		}
		// a single step is over (the tracer sees the flags without TF)
		if (t->single_step) {
			frame->flags &= ~(uint64)(1 << X86_EFLAGS_TF);
			t->single_step = false;
		}
		tracerID = t->tracer;
	}
	notify_tracer(tracerID, thread->id, status, false);

	int resumeSignal = -1;
	for (;;) {
		ConditionVariableEntry entry;
		bool listening;
		{
			MutexLocker locker(sLock);
			tracee* t = find_locked(thread->id);
			if (t == NULL)
				return -1;
			if (t->resume != RESUME_NONE && t->resume != RESUME_LISTEN) {
				// leave the stop: the registers are the thread's again
				resumeSignal = t->resume_signal;
				int32 resume = t->resume;
				// R13b PR 5: selectors the tracer set, each checked when
				// it was set (an entry in use stays loadable,
				// ia32_segments.h); x86_ia32_set_selectors() checks again
				// with the team's LDT on this CPU and loads none if one is
				// not valid
				if (t->ia32 && t->selectors_changed) {
					x86_ia32_set_selectors(t->selectors);
					t->selectors_changed = false;
				}
				t->resume = RESUME_NONE;		// taken
				t->state = STATE_RUNNING;
				t->thread = NULL;
				t->frame = NULL;
				t->listening = false;
				t->syscall_trace = resume == RESUME_SYSCALL;
				if (resume == RESUME_SINGLESTEP) {
					frame->flags |= (1 << X86_EFLAGS_TF);
					t->single_step = true;
				}
				if (resume == RESUME_DETACH) {
					remove_locked(t);
					sDetached.NotifyAll();
				}
				return resumeSignal;
			}
			listening = t->listening;
			t->condition.Add(&entry);
		}
		// Only SIGKILL ends a stop; a listening group-stop also looks for
		// SIGCONT (PTRACE_LISTEN), every 50 ms: an interruptible wait would
		// return at once for any other pending signal
		status_t waitStatus = listening
			? entry.Wait(B_KILL_CAN_INTERRUPT | B_RELATIVE_TIMEOUT, 50000)
			: entry.Wait(B_KILL_CAN_INTERRUPT);
		if (waitStatus == B_INTERRUPTED || waitStatus == B_TIMED_OUT) {
			sigset_t pending;
			{
				InterruptsSpinLocker signalLocker(thread->team->signal_lock);
				pending = thread->AllPendingSignals();
			}
			if ((pending & KILL_SIGNALS) != 0) {
				MutexLocker locker(sLock);
				tracee* t = find_locked(thread->id);
				if (t != NULL && t->resume == RESUME_DETACH) {
					remove_locked(t);
					sDetached.NotifyAll();
				} else if (t != NULL) {
					t->state = STATE_RUNNING;
					t->thread = NULL;
					t->frame = NULL;
				}
				return -1;
			}
			if (listening && (pending & SIGNAL_TO_MASK(SIGCONT)) != 0) {
				// SIGCONT ends a listening group-stop: the tracee traps
				// again with PTRACE_EVENT_STOP (and SIGTRAP), and takes
				// SIGCONT once resumed
				MutexLocker locker(sLock);
				tracee* t = find_locked(thread->id);
				if (t == NULL)
					return -1;
				t->listening = false;
				t->resume = RESUME_NONE;
				t->stop = STOP_EVENT;
				t->status = (LX_SIGTRAP << 8) | 0x7f
					| (PT_EVENT_STOP << 16);
				t->reported = false;
				t->has_siginfo = false;
				tracerID = t->tracer;
				locker.Unlock();
				notify_tracer(tracerID, thread->id, t->status, false);
			}
		}
	}
}


//! The Linux siginfo of a ptrace trap (syscall and event stops): si_code
//! is the stop's status byte, si_pid the tracee
static void
trap_siginfo(uint8* info, int32 code)
{
	memset(info, 0, 128);
	int32 signo = LX_SIGTRAP;
	memcpy(info, &signo, 4);
	memcpy(info + 8, &code, 4);
	int32 pid = renguin_pid_view(thread_get_current_thread()->team->id);
	memcpy(info + 16, &pid, 4);
}


//! An event stop (PTRACE_EVENT_*); returns the resume signal (ignored by
//! Linux for these stops) or -1
static int
event_stop(int event, uint64 message, bool messageIsPid)
{
	iframe* frame = x86_get_user_iframe();
	if (frame == NULL)
		return -1;
	uint8 info[128];
	trap_siginfo(info, (event << 8) | LX_SIGTRAP);
	return ptrace_stop(STOP_EVENT, (LX_SIGTRAP << 8) | 0x7f | (event << 16),
		info, message, messageIsPid, frame);
}


//! The current thread's options, -1 when it is not traced
static int64
current_options()
{
	if (!maybe_traced(thread_get_current_thread_id()))
		return -1;
	MutexLocker locker(sLock);
	tracee* t = find_locked(thread_get_current_thread_id());
	return t != NULL ? (int64)t->options : -1;
}


// #pragma mark - hooks


/*!	foreign_personality_module_info::signal_delivery: the signal-delivery
	stop (Linux's ptrace_signal()), the group-stop of a traced thread, and
	the stops other parts of this file ask for with SIGNAL_DEBUG_THREAD (a
	non-blockable kernel signal): PTRACE_INTERRUPT, a new child's first
	stop, the exec event.
*/
bool
renguin_ptrace_signal_delivery(Thread* thread, const siginfo_t* info,
	const struct sigaction* handler)
{
	if (!maybe_traced(thread->id))
		return true;

	int haikuSignal = info->si_signo;
	int32 interrupt = 0;
	bool exec = false;
	thread_id former = 0;
	uint32 options;
	bool seized;
	{
		MutexLocker locker(sLock);
		tracee* t = find_locked(thread->id);
		if (t == NULL)
			return true;
		if (t->inject_signal != 0 && t->inject_signal == haikuSignal) {
			// the tracer's replacement: delivered without a second stop
			t->inject_signal = 0;
			return true;
		}
		if (haikuSignal == SIGNAL_DEBUG_THREAD) {
			interrupt = t->interrupt;
			t->interrupt = 0;
			exec = t->exec_pending;
			former = t->exec_former;
			t->exec_pending = false;
		}
		options = t->options;
		seized = t->seized;
	}

	iframe* frame = x86_get_user_iframe();
	if (frame == NULL)
		return true;

	if (haikuSignal == SIGNAL_DEBUG_THREAD) {
		if (exec) {
			if ((options & PT_O_TRACEEXEC) != 0) {
				event_stop(PT_EVENT_EXEC, former, true);
			} else {
				// legacy: a SIGTRAP after the exec, as Linux sends one
				uint8 trapInfo[128];
				memset(trapInfo, 0, sizeof(trapInfo));
				int32 signo = LX_SIGTRAP;
				memcpy(trapInfo, &signo, 4);
				int resumeSignal = ptrace_stop(STOP_SIGNAL,
					(LX_SIGTRAP << 8) | 0x7f, trapInfo, 0, false, frame);
				if (resumeSignal > 0) {
					MutexLocker locker(sLock);
					tracee* t = find_locked(thread->id);
					int resumeHaiku = haiku_signal(resumeSignal);
					if (t != NULL && resumeHaiku > 0) {
						t->inject_signal = resumeHaiku;
						locker.Unlock();
						send_to_thread(thread->id, resumeHaiku, SI_USER);
					}
				}
			}
		}
		if (exec) {
			// then execve's syscall-exit-stop, as Linux reports it after
			// the event (its result 0, the new program's registers)
			bool syscallTrace;
			{
				MutexLocker locker(sLock);
				tracee* t = find_locked(thread->id);
				syscallTrace = t != NULL && t->syscall_trace;
				if (syscallTrace)
					t->syscall_op = 2;
			}
			if (syscallTrace) {
				frame->orig_rax = 59;		// execve
				frame->ax = 0;
				int32 code = LX_SIGTRAP
					| ((options & PT_O_TRACESYSGOOD) != 0 ? 0x80 : 0);
				uint8 trapInfo[128];
				trap_siginfo(trapInfo, code);
				int resumeSignal = ptrace_stop(STOP_SYSCALL_EXIT,
					(code << 8) | 0x7f, trapInfo, 0, false, frame);
				if (resumeSignal > 0) {
					send_to_thread(thread->id, haiku_signal(resumeSignal),
						SI_USER);
				}
			}
		}
		if (interrupt != 0) {
			uint8 trapInfo[128];
			trap_siginfo(trapInfo, (PT_EVENT_STOP << 8) | LX_SIGTRAP);
			ptrace_stop(STOP_EVENT, (interrupt << 8) | 0x7f
				| (PT_EVENT_STOP << 16), trapInfo, 0, false, frame);
		}
		return true;		// (ignored by default)
	}

	int linuxSignal = renguin_signal_from_haiku(haikuSignal);
	if (linuxSignal <= 0)
		return true;		// a Haiku-only signal: not Linux's to see

	uint8 linuxInfo[128];
	renguin_siginfo_to_linux(info, linuxSignal, linuxInfo);
	int resumeSignal = ptrace_stop(STOP_SIGNAL, (linuxSignal << 8) | 0x7f,
		linuxInfo, 0, false, frame);
	if (resumeSignal <= 0)
		return false;		// suppressed, or killed

	if (resumeSignal != linuxSignal) {
		// another signal in its place, delivered without a stop
		int resumeHaiku = haiku_signal(resumeSignal);
		if (resumeHaiku <= 0)
			return false;
		{
			MutexLocker locker(sLock);
			tracee* t = find_locked(thread->id);
			if (t != NULL)
				t->inject_signal = resumeHaiku;
		}
		send_to_thread(thread->id, resumeHaiku, SI_USER);
		return false;
	}

	// a stop signal with its default action: the group-stop happens for
	// the tracer (PTRACE_EVENT_STOP for a seized tracee), not as Haiku's
	// job control stop
	bool stopSignal = linuxSignal == LX_SIGSTOP || linuxSignal == LX_SIGTSTP
		|| linuxSignal == LX_SIGTTIN || linuxSignal == LX_SIGTTOU;
	if (stopSignal && handler->sa_handler == SIG_DFL) {
		ptrace_stop(STOP_GROUP, (linuxSignal << 8) | 0x7f
			| (seized ? PT_EVENT_STOP << 16 : 0), NULL, 0, false, frame);
		return false;
	}
	return true;
}


/*!	System call entry (renguin_syscall(), before the seccomp check): the
	syscall-enter-stop of PTRACE_SYSCALL. Returns false when the call is not
	to run: the tracer set orig_rax to -1 (rax is then the result), or the
	thread is being killed.
*/
bool
renguin_ptrace_syscall_entry(iframe* frame)
{
	if (!maybe_traced(thread_get_current_thread_id()))
		return true;
	Thread* thread = thread_get_current_thread();
	uint32 options;
	{
		MutexLocker locker(sLock);
		tracee* t = find_locked(thread->id);
		if (t == NULL || !t->syscall_trace)
			return true;
		options = t->options;
		t->syscall_op = 1;
		t->syscall_nr = frame->orig_rax;
	}
	int32 code = LX_SIGTRAP
		| ((options & PT_O_TRACESYSGOOD) != 0 ? 0x80 : 0);
	uint8 info[128];
	trap_siginfo(info, code);
	frame->ax = (uint64)-RENGUIN_ENOSYS;
	int resumeSignal = ptrace_stop(STOP_SYSCALL_ENTRY, (code << 8) | 0x7f,
		info, 0, false, frame);
	if (resumeSignal < 0)
		return false;
	if (resumeSignal > 0)
		send_to_thread(thread->id, haiku_signal(resumeSignal), SI_USER);
	return (int64)frame->orig_rax != -1;
}


/*!	System call exit (the end of renguin_syscall()): the events this call
	made (fork, vfork, clone, and vfork-done), then the syscall-exit-stop.
*/
void
renguin_ptrace_syscall_exit(iframe* frame)
{
	if (!maybe_traced(thread_get_current_thread_id()))
		return;
	Thread* thread = thread_get_current_thread();
	int32 event;
	uint64 message;
	bool vforkDone;
	bool syscallTrace;
	uint32 options;
	{
		MutexLocker locker(sLock);
		tracee* t = find_locked(thread->id);
		if (t == NULL)
			return;
		event = t->pending_event;
		message = t->pending_msg;
		vforkDone = t->vfork_done;
		t->pending_event = 0;
		t->vfork_done = false;
		syscallTrace = t->syscall_trace;
		options = t->options;
	}
	if (event != 0 && event_stop(event, message, true) < 0)
		return;		// killed
	if (vforkDone)
		event_stop(PT_EVENT_VFORK_DONE, message, true);
	if (!syscallTrace)
		return;
	{
		MutexLocker locker(sLock);
		tracee* t = find_locked(thread->id);
		if (t == NULL || !t->syscall_trace)
			return;
		t->syscall_op = 2;
	}
	int32 code = LX_SIGTRAP
		| ((options & PT_O_TRACESYSGOOD) != 0 ? 0x80 : 0);
	uint8 info[128];
	trap_siginfo(info, code);
	int resumeSignal = ptrace_stop(STOP_SYSCALL_EXIT, (code << 8) | 0x7f,
		info, 0, false, frame);
	if (resumeSignal > 0)
		send_to_thread(thread->id, haiku_signal(resumeSignal), SI_USER);
}


/*!	seccomp's SECCOMP_RET_TRACE (seccomp.cpp): with a tracer that asked for
	PTRACE_O_TRACESECCOMP, the PTRACE_EVENT_SECCOMP stop, the filter's data
	as the event message. Returns false when there is no such tracer (the
	call is then ENOSYS, as Linux) or the thread is being killed; true when
	the tracer resumed it: the caller looks at orig_rax again (-1 skips the
	call) and runs the filters again for the call it now names (Linux 4.8's
	recheck_after_trace).
*/
bool
renguin_ptrace_seccomp_stop(iframe* frame, uint32 data)
{
	if (atomic_get(&sTraceeCount) == 0)
		return false;
	{
		MutexLocker locker(sLock);
		tracee* t = find_locked(thread_get_current_thread_id());
		if (t == NULL || (t->options & PT_O_TRACESECCOMP) == 0)
			return false;
		t->syscall_op = 3;
		t->syscall_nr = frame->orig_rax;
		t->seccomp_data = data;
	}
	uint8 info[128];
	trap_siginfo(info, (PT_EVENT_SECCOMP << 8) | LX_SIGTRAP);
	return ptrace_stop(STOP_EVENT, (LX_SIGTRAP << 8) | 0x7f
		| (PT_EVENT_SECCOMP << 16), info, data, false, frame) >= 0;
}


/*!	exit() and exit_group() of a tracee (threads.cpp, syscall.cpp):
	PTRACE_EVENT_EXIT before it ends, its status as the message.
*/
void
renguin_ptrace_exit_event(int exitCode)
{
	int64 options = current_options();
	if (options < 0 || (options & PT_O_TRACEEXIT) == 0)
		return;
	event_stop(PT_EVENT_EXIT, (uint64)((exitCode & 0xff) << 8), false);
}


//! clone() of a process, before _user_fork(): what the fork hook's
//! renguin_ptrace_new_child() needs to tell fork, vfork and clone apart
void
renguin_ptrace_fork_flags(uint64 flags)
{
	if (atomic_get(&sTraceeCount) == 0)
		return;
	MutexLocker locker(sLock);
	tracee* t = find_locked(thread_get_current_thread_id());
	if (t != NULL)
		t->fork_flags = flags;
}


/*!	A new thread or child team (exec.cpp, threads.cpp), before it runs:
	with the creator traced and its tracer asking for the event, the new
	thread (\a child, of \a childTeam) is traced by the same tracer, and the
	creator stops with the event at the end of its system call. The new
	thread's first stop is made when it first enters userland
	(renguin_ptrace_thread_starting()).
*/
void
renguin_ptrace_new_child(thread_id child, team_id childTeam, uint64 cloneFlags,
	bool thread)
{
	if (atomic_get(&sTraceeCount) == 0)
		return;
	MutexLocker locker(sLock);
	tracee* parent = find_locked(thread_get_current_thread_id());
	if (parent == NULL)
		return;
	if (!thread)
		cloneFlags = parent->fork_flags;
	const uint64 kCloneVfork = 0x00004000;
	const uint64 kCloneUntraced = 0x00800000;
	int event;
	uint32 option;
	if ((cloneFlags & kCloneVfork) != 0) {
		event = PT_EVENT_VFORK;
		option = PT_O_TRACEVFORK;
	} else if (thread || (cloneFlags & 0xff) != (uint64)LX_SIGCHLD) {
		event = PT_EVENT_CLONE;
		option = PT_O_TRACECLONE;
	} else {
		event = PT_EVENT_FORK;
		option = PT_O_TRACEFORK;
	}
	if ((parent->options & option) == 0
		|| ((cloneFlags & kCloneUntraced) != 0 && event == PT_EVENT_CLONE
			&& !thread)) {
		return;
	}
	tracee* t = create_locked(child, childTeam, parent->tracer,
		parent->options, parent->seized, false);
	if (t == NULL)
		return;
	// Linux: a seized tracee's new child traps with PTRACE_EVENT_STOP and
	// SIGSTOP; otherwise it gets a SIGSTOP
	t->interrupt = parent->seized ? LX_SIGSTOP : -1;
	parent->pending_event = event;
	parent->pending_msg = child;
	parent->vfork_done = event == PT_EVENT_VFORK
		&& (parent->options & PT_O_TRACEVFORKDONE) != 0;
		// Renguin's vfork() is a fork(): the parent does not wait, so
		// vfork-done follows the vfork event at once
}


//! A new thread's first entry into userland (threads.cpp's hook): its
//! first stop, asked for by renguin_ptrace_new_child()
void
renguin_ptrace_thread_starting(Thread* thread)
{
	if (!maybe_traced(thread->id))
		return;
	int32 interrupt;
	{
		MutexLocker locker(sLock);
		tracee* t = find_locked(thread->id);
		if (t == NULL || t->interrupt == 0)
			return;
		interrupt = t->interrupt;
		if (interrupt < 0)
			t->interrupt = 0;
	}
	if (interrupt < 0) {
		Signal signal(SIGSTOP, SI_USER, B_OK, thread->team->id);
		send_signal_to_thread(thread, signal, 0);
	} else {
		Signal signal(SIGNAL_DEBUG_THREAD, SI_USER, B_OK, thread->team->id);
		send_signal_to_thread(thread, signal, 0);
	}
}


/*!	A Linux program was loaded into \a team by its thread \a thread (the
	exec event, or the legacy SIGTRAP, at its first entry into userland).
	Records of the team's other threads go: exec ended them.
*/
void
renguin_ptrace_exec(Team* team, Thread* thread)
{
	if (atomic_get(&sTraceeCount) == 0)
		return;
	MutexLocker locker(sLock);
	bool traced = false;
	for (tracee* t = sTracees; t != NULL;) {
		tracee* next = t->next;
		if (t->team == team->id && t->state != STATE_DEAD) {
			if (t->tid == thread->id) {
				t->exec_pending = true;
				t->exec_former = thread->id;
				traced = true;
			} else if (t->state == STATE_RUNNING)
				remove_locked(t);
		}
		t = next;
	}
	locker.Unlock();
	if (traced) {
		Signal signal(SIGNAL_DEBUG_THREAD, SI_USER, B_OK, team->id);
		send_signal_to_thread(thread, signal, 0);
	}
}


//! Whether the team being loaded is traced: a set-uid or set-gid bit is
//! then ignored (Linux's LSM_UNSAFE_PTRACE), as on a nosuid mount
bool
renguin_ptrace_team_traced(team_id team)
{
	if (atomic_get(&sTraceeCount) == 0)
		return false;
	MutexLocker locker(sLock);
	for (tracee* t = sTracees; t != NULL; t = t->next) {
		if (t->team == team && t->state != STATE_DEAD)
			return true;
	}
	return false;
}


/*!	A tracee thread ends with exit() (threads.cpp): its end is reported to
	the tracer (Linux reports a traced thread's exit with __WALL).
*/
void
renguin_ptrace_thread_exit(Thread* thread, int exitCode)
{
	if (!maybe_traced(thread->id))
		return;
	if (thread == thread->team->main_thread)
		return;		// the team's end reports it (renguin_ptrace_team_gone())
	MutexLocker locker(sLock);
	tracee* t = find_locked(thread->id);
	if (t == NULL)
		return;
	t->state = STATE_DEAD;
	t->status = (exitCode & 0xff) << 8;
	t->reported = false;
	team_id tracer = t->tracer;
	locker.Unlock();
	notify_tracer(tracer, thread->id, 0, true);
}


/*!	A team ends or leaves the personality (renguin_team_released()):
	- as a tracee: each traced thread's end is reported to its tracer, but
	  for the main thread of a team whose parent is the tracer (its own
	  wait reports that); a team that executes a native program is
	  detached;
	- as a tracer: its tracees are detached, or killed with
	  PTRACE_O_EXITKILL, and its unreaped reports dropped;
	- its PR_SET_PTRACER grant goes.
*/
void
renguin_ptrace_team_gone(Team* team, bool dying, bool neverStarted)
{
	if (neverStarted)
		dying = false;		// a failed fork: nothing to report
	if (atomic_get(&sTraceeCount) == 0 && sGrants == NULL)
		return;

	int32 status = 0;
	if (dying) {
		TeamLocker teamLocker(team);
		if (team->exit.initialized) {
			int linuxSignal = renguin_signal_from_haiku(team->exit.signal);
			if (linuxSignal == 0)
				linuxSignal = LX_SIGKILL;
			switch (team->exit.reason) {
				case CLD_EXITED:
					status = (team->exit.status & 0xff) << 8;
					break;
				case CLD_DUMPED:
					status = linuxSignal | 0x80;
					break;
				default:
					status = linuxSignal;
					break;
			}
		} else
			status = LX_SIGKILL;
	}

	// (in rounds of up to kBatch: a round that fills its lists stops and
	// the next one goes on where it left off; PR #103 review, finding 7)
	const int32 kBatch = 32;
	bool more = true;
	while (more) {
	more = false;
	team_id kill[kBatch];
	int32 killCount = 0;
	team_id notify[kBatch];
	thread_id notifyThread[kBatch];
	int32 notifyCount = 0;
	{
		MutexLocker locker(sLock);
		for (ptracer_grant** link = &sGrants; *link != NULL;) {
			ptracer_grant* grant = *link;
			if (grant->team == team->id || grant->ptracer == team->id) {
				*link = grant->next;
				free(grant);
			} else
				link = &grant->next;
		}
		for (tracee* t = sTracees; t != NULL;) {
			tracee* next = t->next;
			if (notifyCount == kBatch || killCount == kBatch) {
				more = true;
				break;
			}
			if (t->team == team->id && t->state != STATE_DEAD) {
				if (!dying || (t->tracer_is_parent && t->tid == team->id)
					|| t->state == STATE_STOPPED
					|| t->resume != RESUME_NONE) {
					if (!dying) {
						ptrace_log("team %" B_PRId32 " runs a native "
							"program: thread %" B_PRId32 " detached",
							team->id, t->tid);
					}
					if (t->state == STATE_STOPPED
						|| t->resume != RESUME_NONE) {
						t->resume = RESUME_DETACH;
						t->condition.NotifyAll();
					} else
						remove_locked(t);
				} else {
					t->state = STATE_DEAD;
					t->status = status;
					t->reported = false;
					notify[notifyCount] = t->tracer;
					notifyThread[notifyCount++] = t->tid;
				}
			} else if (t->tracer == team->id) {
				if (t->state == STATE_DEAD)
					remove_locked(t);
				else {
					if (dying && (t->options & PT_O_EXITKILL) != 0)
						kill[killCount++] = t->team;
					if (t->state == STATE_STOPPED
						|| t->resume != RESUME_NONE) {
						// (left to its tracee, which removes it when it
						// wakes; no longer this tracer's, so that the next
						// round does not queue it again: PR #103 follow-up)
						t->tracer = -1;
						t->options &= ~(uint32)PT_O_EXITKILL;
						t->resume = RESUME_DETACH;
						t->resume_signal = 0;
						t->condition.NotifyAll();
					} else
						remove_locked(t);
				}
			}
			t = next;
		}
	}
	for (int32 i = 0; i < notifyCount; i++)
		notify_tracer(notify[i], notifyThread[i], 0, true);
	for (int32 i = 0; i < killCount; i++) {
		Signal signal(SIGKILL, SI_USER, B_OK, team->id);
		send_signal_to_team_id(kill[i], signal, 0);
	}
	}
}


// #pragma mark - who may trace whom


//! Whether \a team is \a ancestor or one of its descendants.
static bool
team_descends_from(team_id team, team_id ancestor)
{
	for (int depth = 0; depth < 1024; depth++) {
		if (team == ancestor)
			return true;
		Team* object = Team::Get(team);
		if (object == NULL)
			return false;
		BReference<Team> reference(object, true);
		object->LockTeamAndParent(false);
		team_id parent = object->parent != NULL ? object->parent->id : -1;
		object->UnlockTeamAndParent();
		if (parent <= 0 || parent == team_get_kernel_team_id())
			return false;
		team = parent;
	}
	return false;
}


//! Yama's ptracer_exception_found(): the target named the caller, or an
//! ancestor of it, or anyone, with PR_SET_PTRACER
static bool
ptracer_exception(team_id target, team_id caller)
{
	team_id ptracer = 0;
	{
		MutexLocker locker(sLock);
		for (ptracer_grant* grant = sGrants; grant != NULL;
				grant = grant->next) {
			if (grant->team == target) {
				ptracer = grant->ptracer;
				break;
			}
		}
	}
	if (ptracer == 0)
		return false;
	return ptracer == -1 || team_descends_from(caller, ptracer);
}


/*!	Linux's __ptrace_may_access() and Yama (security model section 4.7),
	the one check for ATTACH and SEIZE, /proc/<pid>/mem, pidfd_getfd(),
	process_vm_readv()/writev() (ATTACH) and the /proc files of other teams
	(READ). Returns 0 or a negative Linux errno:
	- never the kernel team, never a native team (one that does not run a
	  Linux program), never a team with a native debugger;
	- the caller's IDs (real ones with REALCREDS, effective ones with
	  FSCREDS) must be the target's real, effective and saved IDs, and the
	  target dumpable (PR_SET_DUMPABLE), or the caller holds CAP_SYS_PTRACE
	  over the target's user namespace;
	- ATTACH: never a team running a set-uid or set-gid program (stricter
	  than Linux, where CAP_SYS_PTRACE may); Yama's ptrace_scope 1
	  (switch "ptrace_restricted", on by default): the target is a
	  descendant of the caller, or named it with PR_SET_PTRACER, or the
	  caller holds CAP_SYS_PTRACE over its user namespace;
	- a confined caller (seccomp, no_new_privs or a namespace) reaches only
	  teams its own PID namespace numbers.
	The team itself is always allowed.
*/
int64
renguin_ptrace_may_access(team_id targetID, uint32 mode)
{
	Thread* thread = thread_get_current_thread();
	Team* caller = thread->team;
	if (targetID == team_get_kernel_team_id())
		return -LX_EPERM;
	if (targetID == caller->id)
		return 0;

	Team* target = Team::Get(targetID);
	if (target == NULL)
		return -LX_ESRCH;
	BReference<Team> targetReference(target, true);
	if (!renguin_is_linux_team(target))
		return -LX_EPERM;
	if ((atomic_get(&target->debug_info.flags)
			& B_TEAM_DEBUG_DEBUGGER_INSTALLED) != 0) {
		return -LX_EPERM;
	}

	// a confined caller: only inside its own PID namespace
	if (renguin_confined(renguin_current_confinement())
		&& renguin_pidns_active() && renguin_pid_view(targetID) <= 0) {
		return -LX_EPERM;
	}

	uint32 uid, gid;
	{
		TeamLocker teamLocker(caller);
		bool real = (mode & RENGUIN_PTRACE_MODE_REALCREDS) != 0;
		uid = real ? caller->real_uid : caller->effective_uid;
		gid = real ? caller->real_gid : caller->effective_gid;
	}
	bool sameIDs;
	{
		TeamLocker teamLocker(target);
		sameIDs = target->real_uid == uid && target->effective_uid == uid
			&& target->saved_set_uid == uid && target->real_gid == gid
			&& target->effective_gid == gid && target->saved_set_gid == gid;
	}
	bool dumpable = true;
	bool setID = false;
	for (int attempt = 0;; attempt++) {
		// (renguin_team_released() takes the data away under this lock)
		TeamLocker teamLocker(target);
		renguin_team* data = (renguin_team*)target->personality_data;
		if (data == NULL)
			return -LX_EPERM;		// between programs: nothing to trace
		dumpable = !data->not_dumpable;
		setID = data->secure_exec;
		// a filtered caller: only a team at least as filtered
		int filters = renguin_seccomp_may_trace(target);
		if (filters == 0)
			return -LX_EPERM;
		if (filters > 0)
			break;
		teamLocker.Unlock();
		if (attempt >= 1000)
			return -LX_EAGAIN_;
		snooze(1000);
	}

	renguin_userns* ns = renguin_team_userns(targetID);
	bool capable = renguin_userns_capable(LX_CAP_SYS_PTRACE_, ns);
	renguin_userns_put(ns);

	if ((!sameIDs || !dumpable) && !capable)
		return -LX_EPERM;
	if ((mode & RENGUIN_PTRACE_MODE_ATTACH) != 0) {
		if (setID)
			return -LX_EPERM;
		if (sRestricted && !capable
			&& !team_descends_from(targetID, caller->id)
			&& !ptracer_exception(targetID, caller->id)) {
			return -LX_EPERM;
		}
	}
	return 0;
}


/*!	prctl(PR_SET_PTRACER): \a ptracer (a pid of the caller's namespace) may
	attach to the calling team although it is no ancestor; 0 takes the
	grant back, PR_SET_PTRACER_ANY (-1) lets any team (Yama).
*/
int64
renguin_ptrace_set_ptracer(int64 ptracer)
{
	team_id self = thread_get_current_thread()->team->id;
	team_id host = 0;
	if (ptracer == -1 || (uint64)ptracer == 0xffffffffffffffffULL)
		host = -1;
	else if (ptracer != 0) {
		int32 found = renguin_pid_host((int32)ptracer);
		if (found <= 0)
			return -LX_EINVAL;
		Thread* object = Thread::Get(found);
		if (object == NULL)
			return -LX_EINVAL;
		host = object->team->id;
		object->ReleaseReference();
	}
	MutexLocker locker(sLock);
	for (ptracer_grant** link = &sGrants; *link != NULL;
			link = &(*link)->next) {
		if ((*link)->team == self) {
			ptracer_grant* grant = *link;
			if (host == 0) {
				*link = grant->next;
				free(grant);
			} else
				grant->ptracer = host;
			return 0;
		}
	}
	if (host == 0)
		return 0;
	ptracer_grant* grant = (ptracer_grant*)calloc(1, sizeof(ptracer_grant));
	if (grant == NULL)
		return -LX_ENOMEM;
	grant->team = self;
	grant->ptracer = host;
	grant->next = sGrants;
	sGrants = grant;
	return 0;
}


void
renguin_ptrace_init()
{
	sDetached.Init(&sDetached, "ptrace detach");
	for (int32 i = 0; i < kCredLocks; i++)
		mutex_init(&sCredLocks[i], "renguin exec credentials");
}


mutex*
renguin_exec_cred_lock(team_id team)
{
	return &sCredLocks[(uint32)team % kCredLocks];
}


void
renguin_ptrace_settings(bool restricted)
{
	sRestricted = restricted;
}


bool
renguin_ptrace_restricted()
{
	return sRestricted;
}


// #pragma mark - the tracer's wait


bool
renguin_ptrace_is_tracer()
{
	if (atomic_get(&sTraceeCount) == 0)
		return false;
	team_id self = thread_get_current_thread()->team->id;
	MutexLocker locker(sLock);
	for (tracee* t = sTracees; t != NULL; t = t->next) {
		if (t->tracer == self)
			return true;
	}
	return false;
}


//! Whether tracee \a t matches wait's \a pid (host IDs: > 0 a thread, -1
//! any, 0 or < -1 a process group: \a group, resolved by the caller)
static bool
wait_matches(tracee* t, int64 pid, pid_t group)
{
	if (pid > 0)
		return t->tid == pid;
	if (pid == -1)
		return true;
	Team* team = Team::Get(t->team);
	if (team == NULL)
		return false;
	BReference<Team> reference(team, true);
	return team->group_id == group;
}


/*!	The tracer's part of wait4() and waitid() (exec.cpp): a stop or an end
	of a tracee matching \a pid (host IDs, wait's conventions). Returns the
	tracee's host thread ID with its Linux wait status (and the ended flag:
	an end, not a stop), 0 when there are matching tracees but nothing to
	report, -ECHILD when there are none. \a consume: the report is taken
	(not WNOWAIT); an end's record goes.
*/
int64
renguin_ptrace_wait(int64 pid, bool consume, int32* _status, bool* _ended)
{
	team_id self = thread_get_current_thread()->team->id;
	pid_t group = 0;
	if (pid == 0)
		group = thread_get_current_thread()->team->group_id;
	else if (pid < -1)
		group = (pid_t)-pid;

	MutexLocker locker(sLock);
	bool any = false;
	for (tracee* t = sTracees; t != NULL; t = t->next) {
		if (t->tracer != self || !wait_matches(t, pid, group))
			continue;
		any = true;
		if (t->reported)
			continue;
		if (t->state == STATE_STOPPED && !t->listening) {
			*_status = t->status;
			*_ended = false;
			if (consume)
				t->reported = true;
			return t->tid;
		}
		if (t->state == STATE_DEAD) {
			thread_id tid = t->tid;
			*_status = t->status;
			*_ended = true;
			if (consume)
				remove_locked(t);
			return tid;
		}
	}
	return any ? 0 : -LX_ECHILD_;
}


// #pragma mark - registers


//! A data segment selector as Linux numbers it
static inline uint64
linux_data_selector(uint16 selector)
{
	return selector == USER_DATA_SELECTOR ? kLinuxUserSS : selector;
}


//! The other way; a selector that is not Linux's __USER_DS stays
static inline uint16
haiku_data_selector(uint64 selector)
{
	return selector == kLinuxUserSS ? (uint16)USER_DATA_SELECTOR
		: (uint16)selector;
}


/*!	The base of the GDT TLS entry \a selector names, for fs_base and
	gs_base; 0 for any other selector (an LDT entry's base is not read: no
	reader of another team's LDT, security model section 7).
*/
static uint64
tls_selector_base(Thread* thread, uint16 selector)
{
	const uint16 index = selector >> 3;
	if ((selector & 4) != 0 || index < IA32_TLS_FIRST_SEGMENT
		|| index >= IA32_TLS_FIRST_SEGMENT + IA32_TLS_SEGMENT_COUNT) {
		return 0;
	}
	uint64 descriptor = x86_ia32_get_tls(thread,
		index - IA32_TLS_FIRST_SEGMENT);
	return (uint32)(((descriptor >> 16) & 0xffffff)
		| ((descriptor >> 32) & 0xff000000));
}


/*!	Whether a tracer may put \a selector (Haiku's numbering) into a data
	segment register of the stopped i386 tracee \a t that holds \a current:
	the one it has, null, or (RPL 3) the user data segment or one of the
	thread's GDT TLS entries in use. A new LDT selector is refused (EIO): it
	would need a look at another team's LDT (follow-up (c) of the #133
	review); the tracee's own LDT selectors stay settable as they are.
*/
static bool
tracer_selector_valid(tracee* t, uint16 selector, uint16 current)
{
	if (selector == current || (selector & ~3) == 0)
		return true;
	if ((selector & 3) != 3 || (selector & 4) != 0)
		return false;
	return x86_ia32_selector_valid(t->thread, selector);
}



static void
get_regs(tracee* t, uint64* regs)
{
	iframe* frame = t->frame;
	Thread* thread = t->thread;
	if (t->ia32) {
		// R13b PR 5: an i386 thread, as Linux shows a compat task to a
		// 64-bit tracer: 32-bit values, r8-r15 0, orig_rax sign-extended
		// (-1: not in a call), Linux's selectors, the bases of the TLS
		// entries FS and GS name
		memset(regs, 0, 27 * sizeof(uint64));
		regs[4] = (uint32)frame->bp;
		regs[5] = (uint32)frame->bx;
		regs[10] = (uint32)frame->ax;
		regs[11] = (uint32)frame->cx;
		regs[12] = (uint32)frame->dx;
		regs[13] = (uint32)frame->si;
		regs[14] = (uint32)frame->di;
		regs[15] = (uint64)(int64)(int32)frame->orig_rax;
		regs[16] = (uint32)frame->ip;
		regs[17] = frame->cs == USER32_CODE_SELECTOR ? kLinuxUser32CS
			: kLinuxUserCS;
		regs[18] = (uint32)frame->flags;
		regs[19] = (uint32)frame->sp;
		regs[20] = kLinuxUserSS;
		regs[21] = tls_selector_base(thread, t->selectors.fs);
		regs[22] = tls_selector_base(thread, t->selectors.gs);
		regs[23] = linux_data_selector(t->selectors.ds);
		regs[24] = linux_data_selector(t->selectors.es);
		regs[25] = linux_data_selector(t->selectors.fs);
		regs[26] = linux_data_selector(t->selectors.gs);
		return;
	}
	regs[0] = frame->r15;
	regs[1] = frame->r14;
	regs[2] = frame->r13;
	regs[3] = frame->r12;
	regs[4] = frame->bp;
	regs[5] = frame->bx;
	regs[6] = frame->r11;
	regs[7] = frame->r10;
	regs[8] = frame->r9;
	regs[9] = frame->r8;
	regs[10] = frame->ax;
	regs[11] = frame->cx;
	regs[12] = frame->dx;
	regs[13] = frame->si;
	regs[14] = frame->di;
	regs[15] = frame->orig_rax;
	regs[16] = frame->ip;
	regs[17] = kLinuxUserCS;
	regs[18] = frame->flags;
	regs[19] = frame->sp;
	regs[20] = kLinuxUserSS;
	regs[21] = thread->user_local_storage;
	regs[22] = thread->arch_info.user_gs_base;
	regs[23] = 0;	// ds
	regs[24] = 0;	// es
	regs[25] = 0;	// fs
	regs[26] = 0;	// gs
}


/*!	R13b PR 5: set_regs() for an i386 thread. CS and SS must stay what
	they are (EIO otherwise): a tracer cannot turn an i386 thread into a
	64-bit one or the other way (Linux lets it; the call's ABI is recorded
	at entry either way, renguin_thread::i386_call, so seccomp checks the
	one that runs; security model section 7). The instruction pointer lies
	below 4 GiB; DS, ES, FS and GS each pass tracer_selector_valid(); the
	other registers are taken as 32-bit values; r8-r15, fs_base and gs_base
	(the selectors decide the bases) are not written.
*/
static int64
set_regs32(tracee* t, const uint64* regs)
{
	iframe* frame = t->frame;
	const uint64 cs = frame->cs == USER32_CODE_SELECTOR ? kLinuxUser32CS
		: kLinuxUserCS;
	if (regs[17] != cs || regs[20] != kLinuxUserSS
		|| regs[16] > 0xffffffffULL) {
		return -LX_EIO;
	}
	ia32_selectors selectors = { haiku_data_selector(regs[23]),
		haiku_data_selector(regs[24]), haiku_data_selector(regs[25]),
		haiku_data_selector(regs[26]) };
	if (regs[23] > 0xffff || regs[24] > 0xffff || regs[25] > 0xffff
		|| regs[26] > 0xffff
		|| !tracer_selector_valid(t, selectors.ds, t->selectors.ds)
		|| !tracer_selector_valid(t, selectors.es, t->selectors.es)
		|| !tracer_selector_valid(t, selectors.fs, t->selectors.fs)
		|| !tracer_selector_valid(t, selectors.gs, t->selectors.gs)) {
		return -LX_EIO;
	}
	frame->bp = (uint32)regs[4];
	frame->bx = (uint32)regs[5];
	frame->ax = (uint32)regs[10];
	frame->cx = (uint32)regs[11];
	frame->dx = (uint32)regs[12];
	frame->si = (uint32)regs[13];
	frame->di = (uint32)regs[14];
	frame->orig_rax = (uint64)(int64)(int32)regs[15];
	frame->ip = (uint32)regs[16];
	frame->flags = (frame->flags & ~(uint64)X86_EFLAGS_USER_SETTABLE_FLAGS)
		| (regs[18] & X86_EFLAGS_USER_SETTABLE_FLAGS);
	frame->sp = (uint32)regs[19];
	if (memcmp(&selectors, &t->selectors, sizeof(selectors)) != 0) {
		t->selectors = selectors;
		t->selectors_changed = true;
	}
	return 0;
}


//! Linux's putreg() checks: an instruction pointer and bases must be user
//! addresses, the flags only the user-settable ones. The selectors are
//! Linux's fixed ones and stay: R13b PR 5, a CS or SS other than the
//! reported one is EIO (see set_regs32()); the data selectors are not used
//! by 64-bit code and are not written
static int64
set_regs(tracee* t, const uint64* regs)
{
	if (t->ia32)
		return set_regs32(t, regs);
	if (regs[17] != kLinuxUserCS || regs[20] != kLinuxUserSS)
		return -LX_EIO;
	if (!IS_USER_ADDRESS(regs[16]) || (regs[21] != 0
			&& !IS_USER_ADDRESS(regs[21]))
		|| (regs[22] != 0 && !IS_USER_ADDRESS(regs[22]))) {
		return -LX_EIO;
	}
	iframe* frame = t->frame;
	Thread* thread = t->thread;
	frame->r15 = regs[0];
	frame->r14 = regs[1];
	frame->r13 = regs[2];
	frame->r12 = regs[3];
	frame->bp = regs[4];
	frame->bx = regs[5];
	frame->r11 = regs[6];
	frame->r10 = regs[7];
	frame->r9 = regs[8];
	frame->r8 = regs[9];
	frame->ax = regs[10];
	frame->cx = regs[11];
	frame->dx = regs[12];
	frame->si = regs[13];
	frame->di = regs[14];
	frame->orig_rax = regs[15];
	frame->ip = regs[16];
	frame->flags = (frame->flags & ~(uint64)X86_EFLAGS_USER_SETTABLE_FLAGS)
		| (regs[18] & X86_EFLAGS_USER_SETTABLE_FLAGS);
	frame->sp = regs[19];
	thread->user_local_storage = regs[21];
	thread->arch_info.user_gs_base = regs[22];
		// loaded when the thread is switched in (arch_thread.cpp's
		// foreign-ABI case)
	return 0;
}


/*!	R13b PR 5: the i386 struct user_regs_struct (PTRACE_GETREGSET
	NT_PRSTATUS of an i386 tracee, as Linux's regset view of a compat task)
	from the x86-64 one, and back over it (set_regs() checks the result).
*/
static void
regs_to_i386(const uint64* regs, i386_user_regs* out)
{
	out->ebx = (uint32)regs[5];
	out->ecx = (uint32)regs[11];
	out->edx = (uint32)regs[12];
	out->esi = (uint32)regs[13];
	out->edi = (uint32)regs[14];
	out->ebp = (uint32)regs[4];
	out->eax = (uint32)regs[10];
	out->xds = (uint32)regs[23];
	out->xes = (uint32)regs[24];
	out->xfs = (uint32)regs[25];
	out->xgs = (uint32)regs[26];
	out->orig_eax = (uint32)regs[15];
	out->eip = (uint32)regs[16];
	out->xcs = (uint32)regs[17];
	out->eflags = (uint32)regs[18];
	out->esp = (uint32)regs[19];
	out->xss = (uint32)regs[20];
}


static void
regs_from_i386(const i386_user_regs* in, uint64* regs)
{
	regs[5] = in->ebx;
	regs[11] = in->ecx;
	regs[12] = in->edx;
	regs[13] = in->esi;
	regs[14] = in->edi;
	regs[4] = in->ebp;
	regs[10] = in->eax;
	regs[23] = in->xds & 0xffff;
	regs[24] = in->xes & 0xffff;
	regs[25] = in->xfs & 0xffff;
	regs[26] = in->xgs & 0xffff;
	regs[15] = (uint64)(int64)(int32)in->orig_eax;
	regs[16] = in->eip;
	regs[17] = in->xcs & 0xffff;
	regs[18] = in->eflags;
	regs[19] = in->esp;
	regs[20] = in->xss & 0xffff;
}


static uint8*
fpu_state(tracee* t)
{
	return t->frame->fpu != NULL ? (uint8*)t->frame->fpu
		: (uint8*)t->thread->arch_info.user_fpu_state;
}


//! The FXSAVE image (512 bytes), with what XSAVE(C) skipped filled in
static void
get_fpregs(tracee* t, uint8* out)
{
	uint8 state[kXSaveHeaderOffset + 64];
	memcpy(state, fpu_state(t), gHasXsave ? sizeof(state) : kFXSaveSize);
	x86_complete_user_fpu_state(state);
	memcpy(out, state, kFXSaveSize);
	memset(out + kXCR0Offset, 0, kFXSaveSize - kXCR0Offset);
}


extern arch_thread gInitialState;


//! Linux's xfpregs_set(): MXCSR bits the CPU lacks are EINVAL
static bool
valid_mxcsr(const uint8* fxsave)
{
	uint32 mask;
	memcpy(&mask, (const uint8*)gInitialState.user_fpu_state + 28,
		sizeof(mask));
	if (mask == 0)
		mask = 0xffbf;
	uint32 mxcsr;
	memcpy(&mxcsr, fxsave + 24, sizeof(mxcsr));
	return (mxcsr & ~mask) == 0;
}


static void
set_fpregs(tracee* t, const uint8* in)
{
	uint8* state = fpu_state(t);
	memcpy(state, in, kXCR0Offset);
	if (gHasXsave) {
		uint64 xstateBV;
		memcpy(&xstateBV, state + kXSaveHeaderOffset, sizeof(xstateBV));
		xstateBV |= 3;
		memcpy(state + kXSaveHeaderOffset, &xstateBV, sizeof(xstateBV));
	}
	x86_sanitize_user_fpu_state(state);
	t->frame->fpu = state;
}


//! NT_X86_XSTATE as far as Renguin offers it: x87, SSE and AVX in the
//! standard (uncompacted) layout, the enabled mask at sw_reserved[0]
static size_t
xstate_size()
{
	if (!gHasXsave)
		return 0;
	return (gXsaveMask & 4) != 0 ? kXStateAVXOffset + kXStateAVXSize
		: kXStateAVXOffset;
}


static void
get_xstate(tracee* t, uint8* out)
{
	size_t size = xstate_size();
	memset(out, 0, size);
	const uint8* state = fpu_state(t);
	uint8 legacy[kXSaveHeaderOffset + 64];
	memcpy(legacy, state, sizeof(legacy));
	x86_complete_user_fpu_state(legacy);
	memcpy(out, legacy, kFXSaveSize);
	uint64 mask = gXsaveMask & 7;
	memset(out + kXCR0Offset, 0, kFXSaveSize - kXCR0Offset);
	memcpy(out + kXCR0Offset, &mask, sizeof(mask));
	uint64 xstateBV;
	memcpy(&xstateBV, state + kXSaveHeaderOffset, sizeof(xstateBV));
	xstateBV = (xstateBV | 3) & mask;
	memcpy(out + kXSaveHeaderOffset, &xstateBV, sizeof(xstateBV));
	// (XCOMP_BV 0: standard layout.) The AVX component is the first
	// extended one, at 576 in the standard and in the compacted layout.
	if (size > kXStateAVXOffset && (xstateBV & 4) != 0)
		memcpy(out + kXStateAVXOffset, state + kXStateAVXOffset,
			kXStateAVXSize);
}


static void
set_xstate(tracee* t, const uint8* in, size_t size)
{
	uint8* state = fpu_state(t);
	memcpy(state, in, min_c(size, kXCR0Offset));
	if (size >= kXSaveHeaderOffset + 8) {
		uint64 wanted;
		memcpy(&wanted, in + kXSaveHeaderOffset, sizeof(wanted));
		uint64 xstateBV;
		memcpy(&xstateBV, state + kXSaveHeaderOffset, sizeof(xstateBV));
		xstateBV |= 3;
		if (size >= kXStateAVXOffset + kXStateAVXSize
			&& xstate_size() > kXStateAVXOffset && (wanted & 4) != 0) {
			memcpy(state + kXStateAVXOffset, in + kXStateAVXOffset,
				kXStateAVXSize);
			xstateBV |= 4;
		} else if ((wanted & 4) == 0)
			xstateBV &= ~(uint64)4;
		memcpy(state + kXSaveHeaderOffset, &xstateBV, sizeof(xstateBV));
	}
	x86_sanitize_user_fpu_state(state);
	t->frame->fpu = state;
}


// #pragma mark - the system call


//! The caller's tracee \a tid (host ID); with \a stopped, only in a
//! ptrace-stop (and not listening)
static tracee*
caller_tracee_locked(thread_id tid, bool stopped)
{
	team_id self = thread_get_current_thread()->team->id;
	tracee* t = find_locked(tid);
	if (t == NULL || t->tracer != self)
		return NULL;
	if (stopped && (t->state != STATE_STOPPED || t->listening))
		return NULL;
	return t;
}


static int64
traceme()
{
	Thread* thread = thread_get_current_thread();
	Team* team = thread->team;
	team->LockTeamAndParent(false);
	team_id parent = team->parent != NULL ? team->parent->id : -1;
	team->UnlockTeamAndParent();
	if (parent <= 0)
		return -LX_EPERM;
	Team* parentTeam = Team::Get(parent);
	if (parentTeam == NULL)
		return -LX_EPERM;
	BReference<Team> reference(parentTeam, true);
	if (!renguin_is_linux_team(parentTeam))
		return -LX_EPERM;		// a native parent cannot trace

	// PR #103 review (finding 5): the attach rules in reverse, the parent
	// as the tracer (Linux's cap_ptrace_traceme(), with Renga's own rules):
	// never a set-uid program; the parent of the same user on every one of
	// this team's IDs, and this team dumpable, unless the parent has
	// CAP_SYS_PTRACE (root in the first user namespace); a filtered parent
	// only of a team at least as filtered
	MutexLocker credLocker(renguin_exec_cred_lock(team->id));
	{
		renguin_team* data = (renguin_team*)team->personality_data;
		if (data == NULL || data->secure_exec)
			return -LX_EPERM;
		uint32 uid, gid;
		bool parentCapable;
		for (int attempt = 0;; attempt++) {
			TeamLocker parentLocker(parentTeam);
			renguin_team* parentData
				= (renguin_team*)parentTeam->personality_data;
			if (parentData == NULL)
				return -LX_EPERM;
			uid = parentTeam->real_uid;
			gid = parentTeam->real_gid;
			parentCapable = !parentData->as_user
				&& parentTeam->effective_uid == 0
				&& parentData->userns == NULL && data->userns == NULL;
			int filters = renguin_seccomp_team_may_trace(parentTeam, team);
			if (filters == 0)
				return -LX_EPERM;
			if (filters > 0)
				break;
			parentLocker.Unlock();
			if (attempt >= 1000)
				return -LX_EAGAIN_;
			snooze(1000);
		}
		bool sameIDs;
		{
			TeamLocker teamLocker(team);
			sameIDs = team->real_uid == uid && team->effective_uid == uid
				&& team->saved_set_uid == uid && team->real_gid == gid
				&& team->effective_gid == gid && team->saved_set_gid == gid;
		}
		if ((!sameIDs || data->not_dumpable) && !parentCapable)
			return -LX_EPERM;
	}
	MutexLocker locker(sLock);
	if (find_locked(thread->id) != NULL)
		return -LX_EPERM;
	if (create_locked(thread->id, team->id, parent, 0, false, true) == NULL)
		return -LX_ENOMEM;
	return 0;
}


static int64
attach(thread_id tid, bool seize, uint64 addr, uint64 data)
{
	// Linux's ptrace_attach(): an address or unknown options are EIO
	if (seize && (addr != 0 || (data & ~(uint64)PT_O_MASK) != 0))
		return -LX_EIO;
	Thread* thread = Thread::Get(tid);
	if (thread == NULL)
		return -LX_ESRCH;
	BReference<Thread> threadReference(thread, true);
	team_id targetTeam = thread->team->id;
	Team* caller = thread_get_current_thread()->team;
	if (targetTeam == caller->id)
		return -LX_EPERM;		// the caller's own thread group
	// not while the target executes a program (its credentials change)
	MutexLocker credLocker(renguin_exec_cred_lock(targetTeam));
	int64 allowed = renguin_ptrace_may_access(targetTeam,
		RENGUIN_PTRACE_MODE_ATTACH | RENGUIN_PTRACE_MODE_REALCREDS);
	if (allowed != 0)
		return allowed;
	bool parentIsCaller;
	{
		thread->team->LockTeamAndParent(false);
		parentIsCaller = thread->team->parent == caller;
		thread->team->UnlockTeamAndParent();
	}
	{
		MutexLocker locker(sLock);
		if (find_locked(tid) != NULL)
			return -LX_EPERM;
		if (create_locked(tid, targetTeam, caller->id,
				seize ? (uint32)data : 0, seize, parentIsCaller) == NULL) {
			return -LX_ENOMEM;
		}
	}
	if (!seize)
		send_to_thread(tid, SIGSTOP, SI_USER);
	return 0;
}


//! A resuming request (CONT, SYSCALL, SINGLESTEP, DETACH, LISTEN)
static int64
resume(thread_id tid, int32 mode, uint64 data)
{
	if (mode != RESUME_LISTEN && data > (uint64)LX_NSIG)
		return -LX_EIO;
	MutexLocker locker(sLock);
	tracee* t = caller_tracee_locked(tid, true);
	if (t == NULL)
		return -LX_ESRCH;
	if (mode == RESUME_LISTEN) {
		// Linux: in a PTRACE_EVENT_STOP (group-stop or INTERRUPT) of a
		// seized tracee only
		if (!t->seized || (t->stop != STOP_GROUP
				&& !(t->stop == STOP_EVENT
					&& (t->status >> 16) == PT_EVENT_STOP))) {
			return -LX_EIO;
		}
		t->listening = true;
		t->resume = RESUME_LISTEN;
		t->condition.NotifyAll();
		return 0;
	}
	t->resume = mode;
	t->resume_signal = (int32)data;
	// no longer in a ptrace-stop for the tracer from now on (Linux's
	// ptrace_resume()): a second request is ESRCH, its frame is the
	// tracee's again, a wait reports nothing until the next stop
	t->state = STATE_RUNNING;
	t->listening = false;
	t->condition.NotifyAll();
	if (mode != RESUME_DETACH)
		return 0;

	// DETACH is done when it returns (the tracee is no longer the
	// caller's): wait until the tracee has left its stop and its record
	for (int attempt = 0; attempt < 500; attempt++) {
		ConditionVariableEntry entry;
		sDetached.Add(&entry);
		locker.Unlock();
		entry.Wait(B_RELATIVE_TIMEOUT, 10000);
		locker.Lock();
		t = find_locked(tid);
		if (t == NULL || t->resume != RESUME_DETACH)
			return 0;
	}
	return 0;
}


static int64
peek_user(tracee* t, uint64 offset, uint64* _value)
{
	if ((offset & 7) != 0 || offset >= kUserSize)
		return -LX_EIO;
	if (offset < kUserRegsSize) {
		uint64 regs[27];
		get_regs(t, regs);
		*_value = regs[offset / 8];
		return 0;
	}
	if (offset >= kUserDebugRegs) {
		*_value = t->debugreg[(offset - kUserDebugRegs) / 8];
		return 0;
	}
	*_value = 0;
	return 0;
}


static int64
poke_user(tracee* t, uint64 offset, uint64 value)
{
	if ((offset & 7) != 0 || offset >= kUserSize)
		return -LX_EIO;
	if (offset < kUserRegsSize) {
		uint64 regs[27];
		get_regs(t, regs);
		regs[offset / 8] = value;
		return set_regs(t, regs);
	}
	if (offset >= kUserDebugRegs) {
		// The debug registers (u_debugreg): addresses DR0-DR3 and the
		// status DR6 are kept; DR4 and DR5 do not exist; DR7 may only
		// disable (hardware breakpoints and watchpoints for Linux
		// tracees are not offered yet: gdb falls back to software ones)
		int index = (offset - kUserDebugRegs) / 8;
		if (index == 4 || index == 5)
			return -LX_EIO;
		if (index < 4 && value != 0 && !IS_USER_ADDRESS(value))
			return -LX_EIO;
		if (index == 7 && (value & 0xff) != 0)
			return -LX_EIO;
		t->debugreg[index] = value;
		return 0;
	}
	return -LX_EIO;
}


int64
renguin_sys_ptrace(int64 request, int64 pid, uint64 addr, uint64 data)
{
	request = (int32)request;
	if (request == PT_TRACEME)
		return traceme();

	// R4: the pid as the caller's PID namespace numbers it
	pid = (int32)pid;
	if (pid <= 0)
		return -LX_ESRCH;
	int32 host = renguin_pid_host((int32)pid);
	if (host <= 0)
		return -LX_ESRCH;
	thread_id tid = host;

	switch (request) {
		case PT_ATTACH:
			return attach(tid, false, addr, data);
		case PT_SEIZE:
			return attach(tid, true, addr, data);
		case PT_CONT:
			return resume(tid, RESUME_CONT, data);
		case PT_SYSCALL:
			return resume(tid, RESUME_SYSCALL, data);
		case PT_SINGLESTEP:
			return resume(tid, RESUME_SINGLESTEP, data);
		case PT_DETACH:
			return resume(tid, RESUME_DETACH, data);
		case PT_LISTEN:
			return resume(tid, RESUME_LISTEN, data);

		case PT_KILL:
		{
			team_id team;
			{
				MutexLocker locker(sLock);
				tracee* t = caller_tracee_locked(tid, false);
				if (t == NULL)
					return -LX_ESRCH;
				team = t->team;
			}
			Signal signal(SIGKILL, SI_USER, B_OK,
				thread_get_current_thread()->team->id);
			send_signal_to_team_id(team, signal, 0);
			return 0;
		}

		case PT_INTERRUPT:
		{
			MutexLocker locker(sLock);
			tracee* t = caller_tracee_locked(tid, false);
			if (t == NULL)
				return -LX_ESRCH;
			if (!t->seized)
				return -LX_EIO;
			if (t->state == STATE_STOPPED) {
				if (t->listening) {
					// re-trap a listening tracee with PTRACE_EVENT_STOP
					t->listening = false;
					t->resume = RESUME_NONE;
					t->stop = STOP_EVENT;
					t->status = (LX_SIGTRAP << 8) | 0x7f
						| (PT_EVENT_STOP << 16);
					t->reported = false;
					team_id tracer = t->tracer;
					locker.Unlock();
					notify_tracer(tracer, tid, (LX_SIGTRAP << 8) | 0x7f,
						false);
				}
				return 0;
			}
			t->interrupt = LX_SIGTRAP;
			locker.Unlock();
			send_to_thread(tid, SIGNAL_DEBUG_THREAD, SI_USER);
			return 0;
		}

		case PT_PEEKTEXT:
		case PT_PEEKDATA:
		case PT_POKETEXT:
		case PT_POKEDATA:
		{
			team_id team;
			{
				MutexLocker locker(sLock);
				tracee* t = caller_tracee_locked(tid, true);
				if (t == NULL)
					return -LX_ESRCH;
				team = t->team;
			}
			// PR #103 review (finding 2): the image of the stopped tracee,
			// taken before the stop is checked again; an exec since ends
			// the access
			int32 generation = vm_team_exec_generation(team);
			{
				MutexLocker locker(sLock);
				tracee* t = caller_tracee_locked(tid, true);
				if (t == NULL || t->team != team || generation < 0)
					return -LX_ESRCH;
			}
			bool poke = request == PT_POKETEXT || request == PT_POKEDATA;
			uint64 word = poke ? data : 0;
			size_t done;
			if (vm_team_memory_access(team, generation, (addr_t)addr, &word,
					sizeof(word), poke, true, &done) != B_OK) {
				return -LX_EIO;
			}
			if (!poke && renguin_copy_out(data, &word, sizeof(word))
					!= B_OK) {
				return -LX_EFAULT;
			}
			return 0;
		}

		case PT_PEEKUSER:
		{
			uint64 value;
			{
				MutexLocker locker(sLock);
				tracee* t = caller_tracee_locked(tid, true);
				if (t == NULL)
					return -LX_ESRCH;
				int64 result = peek_user(t, addr, &value);
				if (result != 0)
					return result;
			}
			if (renguin_copy_out(data, &value, sizeof(value)) != B_OK)
				return -LX_EFAULT;
			return 0;
		}

		case PT_POKEUSER:
		{
			MutexLocker locker(sLock);
			tracee* t = caller_tracee_locked(tid, true);
			if (t == NULL)
				return -LX_ESRCH;
			return poke_user(t, addr, data);
		}

		case PT_GETREGS:
		{
			uint64 regs[27];
			{
				MutexLocker locker(sLock);
				tracee* t = caller_tracee_locked(tid, true);
				if (t == NULL)
					return -LX_ESRCH;
				get_regs(t, regs);
			}
			if (renguin_copy_out(data, regs, sizeof(regs)) != B_OK)
				return -LX_EFAULT;
			return 0;
		}

		case PT_SETREGS:
		{
			uint64 regs[27];
			if (renguin_copy_in(regs, data, sizeof(regs)) != B_OK)
				return -LX_EFAULT;
			MutexLocker locker(sLock);
			tracee* t = caller_tracee_locked(tid, true);
			if (t == NULL)
				return -LX_ESRCH;
			return set_regs(t, regs);
		}

		case PT_GETFPREGS:
		{
			uint8 fpregs[kFXSaveSize];
			{
				MutexLocker locker(sLock);
				tracee* t = caller_tracee_locked(tid, true);
				if (t == NULL)
					return -LX_ESRCH;
				get_fpregs(t, fpregs);
			}
			if (renguin_copy_out(data, fpregs, sizeof(fpregs)) != B_OK)
				return -LX_EFAULT;
			return 0;
		}

		case PT_SETFPREGS:
		{
			uint8 fpregs[kFXSaveSize];
			if (renguin_copy_in(fpregs, data, sizeof(fpregs)) != B_OK)
				return -LX_EFAULT;
			if (!valid_mxcsr(fpregs))
				return -LX_EINVAL;
			MutexLocker locker(sLock);
			tracee* t = caller_tracee_locked(tid, true);
			if (t == NULL)
				return -LX_ESRCH;
			set_fpregs(t, fpregs);
			return 0;
		}

		case PT_GETREGSET:
		case PT_SETREGSET:
		{
			uint64 vector[2];
			if (renguin_copy_in(vector, data, sizeof(vector)) != B_OK)
				return -LX_EFAULT;
			// R13b PR 5: an i386 tracee's regsets are the i386 ones, as
			// Linux's regset view of a compat task: user_regs_struct of 68
			// bytes, user_i387_struct (FSAVE) for NT_PRFPREG, the FXSAVE
			// image as NT_PRXFPREG
			bool ia32;
			{
				MutexLocker locker(sLock);
				tracee* t = caller_tracee_locked(tid, true);
				if (t == NULL)
					return -LX_ESRCH;
				ia32 = t->ia32;
			}
			size_t size;
			switch (addr) {
				case PT_NT_PRSTATUS:
					size = ia32 ? sizeof(i386_user_regs) : kUserRegsSize;
					break;
				case PT_NT_PRFPREG:
					size = ia32 ? kI386FsaveSize : kFXSaveSize;
					break;
				case PT_NT_PRXFPREG:
					if (!ia32)
						return -LX_EINVAL;
					size = kFXSaveSize;
					break;
				case PT_NT_X86_XSTATE:
					size = xstate_size();
					if (size == 0)
						return -LX_ENODEV_;
					break;
				default:
					return -LX_EINVAL;
			}
			if (vector[1] < size)
				size = vector[1];
			uint8 buffer[kXStateAVXOffset + kXStateAVXSize];
			bool set = request == PT_SETREGSET;
			if (set && renguin_copy_in(buffer, vector[0], size) != B_OK)
				return -LX_EFAULT;
			{
				MutexLocker locker(sLock);
				tracee* t = caller_tracee_locked(tid, true);
				if (t == NULL || t->ia32 != ia32)
					return -LX_ESRCH;
				if (addr == PT_NT_PRSTATUS) {
					uint64 regs[27];
					get_regs(t, regs);
					if (ia32) {
						i386_user_regs regs32;
						regs_to_i386(regs, &regs32);
						if (set) {
							memcpy(&regs32, buffer, size);
							regs_from_i386(&regs32, regs);
							int64 result = set_regs(t, regs);
							if (result != 0)
								return result;
						} else
							memcpy(buffer, &regs32, size);
					} else if (set) {
						memcpy(regs, buffer, size);
						int64 result = set_regs(t, regs);
						if (result != 0)
							return result;
					} else
						memcpy(buffer, regs, size);
				} else if (addr == PT_NT_PRFPREG && ia32) {
					uint8 fpregs[kFXSaveSize];
					uint8 fsave[kI386FsaveSize + 4];
					get_fpregs(t, fpregs);
					renguin_i386_fsave_from_fxsave(fpregs, fsave);
					if (set) {
						memcpy(fsave, buffer, size);
						renguin_i386_fxsave_from_fsave(fsave, fpregs);
						set_fpregs(t, fpregs);
					} else
						memcpy(buffer, fsave, size);
				} else if (addr == PT_NT_PRFPREG
					|| addr == PT_NT_PRXFPREG) {
					uint8 fpregs[kFXSaveSize];
					get_fpregs(t, fpregs);
					if (set) {
						memcpy(fpregs, buffer, size);
						if (!valid_mxcsr(fpregs))
							return -LX_EINVAL;
						set_fpregs(t, fpregs);
					} else
						memcpy(buffer, fpregs, size);
				} else {
					uint8 xstate[kXStateAVXOffset + kXStateAVXSize];
					get_xstate(t, xstate);
					if (set) {
						memcpy(xstate, buffer, size);
						if (!valid_mxcsr(xstate))
							return -LX_EINVAL;
						set_xstate(t, xstate, xstate_size());
					} else
						memcpy(buffer, xstate, size);
				}
			}
			if (!set && renguin_copy_out(vector[0], buffer, size) != B_OK)
				return -LX_EFAULT;
			vector[1] = size;
			if (renguin_copy_out(data + 8, &vector[1], sizeof(uint64))
					!= B_OK) {
				return -LX_EFAULT;
			}
			return 0;
		}

		case PT_GET_THREAD_AREA:
		{
			// R13b PR 5: one of the tracee's GDT TLS entries (12-14), as
			// its get_thread_area() would give it (ia32_tls.cpp)
			uint8 desc[16];
			{
				MutexLocker locker(sLock);
				tracee* t = caller_tracee_locked(tid, true);
				if (t == NULL)
					return -LX_ESRCH;
				int64 result = renguin_i386_thread_area_of(t->thread,
					(int32)addr, desc);
				if (result != 0)
					return result;
			}
			if (renguin_copy_out(data, desc, sizeof(desc)) != B_OK)
				return -LX_EFAULT;
			return 0;
		}

		case PT_SET_THREAD_AREA:
			// not offered: a tracer changes a tracee's thread areas only
			// through its code (security model section 7)
			return -LX_EIO;

		case PT_GETSIGINFO:
		{
			uint8 info[128];
			{
				MutexLocker locker(sLock);
				tracee* t = caller_tracee_locked(tid, true);
				if (t == NULL)
					return -LX_ESRCH;
				if (!t->has_siginfo)
					return -LX_EINVAL;
				memcpy(info, t->siginfo, sizeof(info));
			}
			if (renguin_copy_out(data, info, sizeof(info)) != B_OK)
				return -LX_EFAULT;
			return 0;
		}

		case PT_SETSIGINFO:
		{
			uint8 info[128];
			if (renguin_copy_in(info, data, sizeof(info)) != B_OK)
				return -LX_EFAULT;
			MutexLocker locker(sLock);
			tracee* t = caller_tracee_locked(tid, true);
			if (t == NULL)
				return -LX_ESRCH;
			if (!t->has_siginfo)
				return -LX_EINVAL;
			memcpy(t->siginfo, info, sizeof(info));
			return 0;
		}

		case PT_GETEVENTMSG:
		{
			uint64 message;
			{
				MutexLocker locker(sLock);
				tracee* t = caller_tracee_locked(tid, true);
				if (t == NULL)
					return -LX_ESRCH;
				message = t->event_msg;
				if (t->event_msg_pid)
					message = (uint64)(uint32)renguin_pid_view(
						(int32)message);
			}
			if (renguin_copy_out(data, &message, sizeof(message)) != B_OK)
				return -LX_EFAULT;
			return 0;
		}

		case PT_SETOPTIONS:
		{
			if ((data & ~(uint64)PT_O_MASK) != 0)
				return -LX_EINVAL;
			MutexLocker locker(sLock);
			tracee* t = caller_tracee_locked(tid, true);
			if (t == NULL)
				return -LX_ESRCH;
			t->options = (uint32)data;
			return 0;
		}

		case PT_ARCH_PRCTL:
		{
			uint64 value = 0;
			{
				MutexLocker locker(sLock);
				tracee* t = caller_tracee_locked(tid, true);
				if (t == NULL)
					return -LX_ESRCH;
				switch (data) {
					case PT_ARCH_GET_FS:
						value = t->thread->user_local_storage;
						break;
					case PT_ARCH_GET_GS:
						value = t->thread->arch_info.user_gs_base;
						break;
					case PT_ARCH_SET_FS:
					case PT_ARCH_SET_GS:
						if (addr != 0 && !IS_USER_ADDRESS(addr))
							return -LX_EPERM;
						if (data == PT_ARCH_SET_FS)
							t->thread->user_local_storage = addr;
						else
							t->thread->arch_info.user_gs_base = addr;
						return 0;
					default:
						return -LX_EINVAL;
				}
			}
			if (renguin_copy_out(addr, &value, sizeof(value)) != B_OK)
				return -LX_EFAULT;
			return 0;
		}

		case PT_GET_SYSCALL_INFO:
		{
			// struct ptrace_syscall_info: op, arch, ip, sp, then the
			// entry (nr, args), exit (rval, is_error) or seccomp
			// (nr, args, ret_data) part
			uint8 info[88];
			memset(info, 0, sizeof(info));
			size_t size;
			{
				MutexLocker locker(sLock);
				tracee* t = caller_tracee_locked(tid, true);
				if (t == NULL)
					return -LX_ESRCH;
				iframe* frame = t->frame;
				uint8 op = 0;
				if (t->stop == STOP_SYSCALL_ENTRY)
					op = 1;
				else if (t->stop == STOP_SYSCALL_EXIT)
					op = 2;
				else if (t->stop == STOP_EVENT
					&& (t->status >> 16) == PT_EVENT_SECCOMP)
					op = 3;
				info[0] = op;
				// R13b: AUDIT_ARCH_I386 and the i386 argument registers
				// for an i386 call
				const renguin_thread* callData
					= t->thread != NULL
						? (const renguin_thread*)t->thread->personality_data
						: NULL;
				uint32 arch = renguin_call_audit_arch(callData);
				memcpy(info + 4, &arch, 4);
				uint64 ip = frame->ip;
				uint64 sp = frame->sp;
				memcpy(info + 8, &ip, 8);
				memcpy(info + 16, &sp, 8);
				size = 24;
				if (op == 1 || op == 3) {
					uint64 arguments[6];
					renguin_frame_syscall_args(callData, frame, arguments);
					uint64 values[7] = { frame->orig_rax, arguments[0],
						arguments[1], arguments[2], arguments[3],
						arguments[4], arguments[5] };
					memcpy(info + 24, values, sizeof(values));
					size = 24 + sizeof(values);
					if (op == 3) {
						uint32 retData = (uint32)t->seccomp_data;
						memcpy(info + size, &retData, 4);
						size += 4;
					}
				} else if (op == 2) {
					int64 value = (int64)frame->ax;
					uint8 isError = value < 0 && value >= -4095;
					memcpy(info + 24, &value, 8);
					info[32] = isError;
					size = 33;
				}
			}
			if (addr < size)
				size = addr;
			if (renguin_copy_out(data, info, size) != B_OK)
				return -LX_EFAULT;
			// the full size, as Linux (what the caller would need)
			return info[0] == 0 ? 24 : info[0] == 2 ? 33
				: info[0] == 1 ? 80 : 84;
		}

		default:
			return -LX_EIO;
	}
}


// #pragma mark - process_vm_readv() and process_vm_writev()


int64
renguin_sys_process_vm(int64 pid, uint64 localVectors, uint64 localCount,
	uint64 remoteVectors, uint64 remoteCount, uint64 flags, bool write)
{
	const uint64 kIOVMax = 1024;
	if (flags != 0 || localCount > kIOVMax || remoteCount > kIOVMax)
		return -LX_EINVAL;

	iovec* local = NULL;
	iovec* remote = NULL;
	size_t localTotal = 0, remoteTotal = 0;
	int64 result = 0;
	struct VectorDeleter {
		iovec** a; iovec** b;
		~VectorDeleter() { free(*a); free(*b); }
	} deleter = { &local, &remote };

	if (localCount > 0) {
		local = (iovec*)malloc(localCount * sizeof(iovec));
		if (local == NULL)
			return -LX_ENOMEM;
		if (renguin_copy_in(local, localVectors, localCount * sizeof(iovec))
				!= B_OK) {
			return -LX_EFAULT;
		}
		for (uint64 i = 0; i < localCount; i++) {
			if (local[i].iov_len > (size_t)SSIZE_MAX - localTotal)
				return -LX_EINVAL;
			localTotal += local[i].iov_len;
		}
	}
	if (remoteCount > 0) {
		remote = (iovec*)malloc(remoteCount * sizeof(iovec));
		if (remote == NULL)
			return -LX_ENOMEM;
		if (renguin_copy_in(remote, remoteVectors,
				remoteCount * sizeof(iovec)) != B_OK) {
			return -LX_EFAULT;
		}
		for (uint64 i = 0; i < remoteCount; i++) {
			if (remote[i].iov_len > (size_t)SSIZE_MAX - remoteTotal)
				return -LX_EINVAL;
			remoteTotal += remote[i].iov_len;
		}
	}
	if (localTotal == 0 || remoteTotal == 0)
		return 0;

	// R4: the pid as the caller's namespace numbers it (a thread's ID
	// names its process)
	pid = (int32)pid;
	int32 host = pid > 0 ? renguin_pid_host((int32)pid) : -1;
	if (host <= 0)
		return -LX_ESRCH;
	Thread* thread = Thread::Get(host);
	if (thread == NULL)
		return -LX_ESRCH;
	team_id team = thread->team->id;
	thread->ReleaseReference();

	// PR #103 review (finding 2): the image the check is for, taken before
	// it; an exec since ends the transfer
	int32 generation = vm_team_exec_generation(team);
	if (generation < 0)
		return -LX_ESRCH;
	result = renguin_ptrace_may_access(team, RENGUIN_PTRACE_MODE_ATTACH
		| RENGUIN_PTRACE_MODE_REALCREDS);
	if (result != 0)
		return result;
	ssize_t transferred = process_vm_transfer(team, generation, local,
		localCount, remote, remoteCount, write);
	if (transferred == B_BAD_TEAM_ID)
		return -LX_ESRCH;
	return renguin_encode(transferred);
}


// #pragma mark - /proc/<pid>/mem


struct mem_cookie {
	team_id		team;
	int32		generation;		// the image it was opened for
	off_t		position;
	mutex		lock;
};


static status_t
mem_close(struct file_descriptor* descriptor)
{
	return B_OK;
}


static void
mem_free(struct file_descriptor* descriptor)
{
	mem_cookie* cookie = (mem_cookie*)descriptor->cookie;
	if (cookie == NULL)
		return;
	mutex_destroy(&cookie->lock);
	free(cookie);
}


static status_t
mem_io(struct file_descriptor* descriptor, off_t pos, void* buffer,
	size_t* _length, bool write)
{
	mem_cookie* cookie = (mem_cookie*)descriptor->cookie;
	MutexLocker locker(cookie->lock);
	off_t position = pos == -1 ? cookie->position : pos;
	size_t length = *_length;
	*_length = 0;
	uint8* bounce = (uint8*)malloc(B_PAGE_SIZE);
	if (bounce == NULL)
		return B_NO_MEMORY;
	size_t total = 0;
	status_t status = B_OK;
	bool localFault = false;
	while (total < length) {
		addr_t address = (addr_t)position + total;
		size_t chunk = B_PAGE_SIZE - address % B_PAGE_SIZE;
		if (chunk > length - total)
			chunk = length - total;
		size_t done = 0;
		if (write) {
			if (user_memcpy(bounce, (uint8*)buffer + total, chunk) != B_OK) {
				status = B_BAD_ADDRESS;
				localFault = true;
				break;
			}
			status = vm_team_memory_access(cookie->team, cookie->generation,
				address, bounce, chunk, true, true, &done);
		} else {
			status = vm_team_memory_access(cookie->team, cookie->generation,
				address, bounce, chunk, false, true, &done);
			if (status == B_OK && user_memcpy((uint8*)buffer + total,
					bounce, chunk) != B_OK) {
				status = B_BAD_ADDRESS;
				localFault = true;
				done = 0;
			}
		}
		total += done;
		if (status != B_OK)
			break;
	}
	free(bounce);
	if (pos == -1)
		cookie->position = position + total;
	*_length = total;
	if (total > 0 || status == B_OK)
		return B_OK;
	// Linux's mem_rw(): EFAULT for the caller's buffer, EIO when nothing
	// of the target could be reached
	return localFault ? B_BAD_ADDRESS : B_IO_ERROR;
}


static status_t
mem_read(struct file_descriptor* descriptor, off_t pos, void* buffer,
	size_t* _length)
{
	return mem_io(descriptor, pos, buffer, _length, false);
}


static status_t
mem_write(struct file_descriptor* descriptor, off_t pos, const void* buffer,
	size_t* _length)
{
	return mem_io(descriptor, pos, (void*)buffer, _length, true);
}


static off_t
mem_seek(struct file_descriptor* descriptor, off_t pos, int seekType)
{
	mem_cookie* cookie = (mem_cookie*)descriptor->cookie;
	MutexLocker locker(cookie->lock);
	switch (seekType) {
		case SEEK_SET:
			cookie->position = pos;
			break;
		case SEEK_CUR:
			cookie->position += pos;
			break;
		default:
			return B_BAD_VALUE;
	}
	return cookie->position;
}


static status_t
mem_set_flags(struct file_descriptor* descriptor, int flags)
{
	return B_OK;
}


static status_t
mem_read_stat(struct file_descriptor* descriptor, struct stat* st)
{
	memset(st, 0, sizeof(*st));
	st->st_mode = S_IFREG | 0600;
	st->st_nlink = 1;
	st->st_blksize = B_PAGE_SIZE;
	return B_OK;
}


static struct fd_ops sMemOps = {
	&mem_close,
	&mem_free,
	&mem_read,
	&mem_write,
	NULL,	// readv
	NULL,	// writev
	&mem_seek,
	NULL,	// ioctl
	&mem_set_flags,
	NULL,	// select
	NULL,	// deselect
	NULL,	// read_dir
	NULL,	// rewind_dir
	&mem_read_stat,
	NULL,	// write_stat
};


/*!	/proc/<pid>/mem and /proc/<pid>/task/<tid>/mem (procfs.cpp): the
	team's memory at the file offset, read and written as a debugger does
	(PTRACE_MODE_ATTACH_FSCREDS when opened, as Linux's mm_access(); writes
	reach private read-only pages, as Linux's FOLL_FORCE). Unmapped
	addresses are EIO.
*/
int64
renguin_ptrace_mem_open(team_id team, uint64 linuxFlags)
{
	// PR #103 review (finding 1): the descriptor is for the image it was
	// opened for, not the team: after an exec (a set-uid or native program
	// included: Mempodipper) every access is EIO. Taken before the check.
	int32 generation = vm_team_exec_generation(team);
	if (generation < 0)
		return -LX_ENOENT;
	int64 allowed = renguin_ptrace_may_access(team,
		RENGUIN_PTRACE_MODE_ATTACH | RENGUIN_PTRACE_MODE_FSCREDS);
	if (allowed != 0)
		return allowed == -LX_ESRCH ? -LX_ENOENT : -LX_EACCES;

	mem_cookie* cookie = (mem_cookie*)calloc(1, sizeof(mem_cookie));
	if (cookie == NULL)
		return -LX_ENOMEM;
	cookie->team = team;
	cookie->generation = generation;
	mutex_init(&cookie->lock, "renguin /proc mem");

	file_descriptor* descriptor = alloc_fd();
	if (descriptor == NULL) {
		mutex_destroy(&cookie->lock);
		free(cookie);
		return -LX_ENOMEM;
	}
	descriptor->ops = &sMemOps;
	descriptor->cookie = cookie;
	uint64 access = linuxFlags & 3;
	descriptor->open_mode = access == 1 ? O_WRONLY
		: access == 2 ? O_RDWR : O_RDONLY;

	io_context* context = get_current_io_context(false);
	rw_lock_write_lock(&context->lock);
	int fd = new_fd(context, descriptor);
	if (fd < 0) {
		rw_lock_write_unlock(&context->lock);
		put_fd(descriptor);
		return renguin_encode(fd);
	}
	fd_set_close_on_exec(context, fd, (linuxFlags & 02000000) != 0);
	fd_set_close_on_fork(context, fd, false);
	rw_lock_write_unlock(&context->lock);
	return fd;
}
