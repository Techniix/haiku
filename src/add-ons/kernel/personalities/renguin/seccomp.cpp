/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * seccomp (batch 17): no_new_privs, strict mode and the seccomp() entry
 * (R1a), filter mode (R1b), and SECCOMP_FILTER_FLAG_TSYNC (R1c). The
 * specification is
 * docs/design/renguin-security-model.md, sections 3.1 to 3.6, with rules
 * 2.1 (fail closed), 2.2 (the check comes first), 2.5 (inheritance is
 * one-way) and 2.6 (no unbounded logging).
 *
 * Linux counterparts (6.1, the version Renguin reports): kernel/seccomp.c
 * (__secure_computing_strict(), __seccomp_filter(), seccomp_run_filters(),
 * seccomp_set_mode_filter(), seccomp_prepare_filter(),
 * seccomp_attach_filter(), seccomp_check_filter(), do_seccomp(),
 * prctl_set_seccomp(), prctl_get_seccomp(), seccomp_get_action_avail(),
 * seccomp_get_notif_sizes(), seccomp_can_sync_threads(),
 * seccomp_sync_threads(), is_ancestor()), net/core/filter.c (bpf_check_classic(),
 * chk_code_allowed(), check_load_and_stores(), bpf_convert_filter(), whose
 * converted program gives the run-time semantics and the length the chain
 * limit counts) and kernel/sys.c (prctl's PR_SET_NO_NEW_PRIVS and
 * PR_GET_NO_NEW_PRIVS).
 *
 * All of it is per thread (renguin_thread::confinement). A thread that has
 * no renguin_thread yet (its data is made on demand) has its team's
 * initial_confinement: what the main thread got from the fork()ing or
 * exec'ing thread. Threads made by clone() get their creator's. Nothing
 * clears any of it.
 *
 * A filter chain is an immutable list of reference-counted filters, newest
 * first; each filter holds a reference to the one before it. Threads and
 * teams that inherited a chain share it (section 3.6). Each stored
 * confinement holds one reference (renguin_confinement_copy() and
 * renguin_confinement_put()); a chain is freed when its last holder goes.
 *
 * Who writes a confinement (section 3.6, R1c): a thread's own, that thread
 * (an install, strict mode, no_new_privs), or TSYNC from another thread of
 * the team; the team's initial one, TSYNC. All of these writes are made
 * under the team's renguin_team::lock, and so are the copies that take a
 * reference to a live confinement (clone(), fork(), the /proc lines);
 * thread creation copies its creator's under the same lock, so a thread
 * made while TSYNC runs gets the new chain. The system call entry reads a
 * thread's mode and chain without a lock: TSYNC publishes the chain before
 * the mode (release), the entry reads the mode first (acquire). TSYNC
 * succeeds only when every thread's chain is an ancestor of the caller's,
 * so the chain it replaces stays reachable from the new one: a thread
 * still running the old chain's filters never sees one freed.
 *
 * Not yet: core files (section 6.3; a confined team's core-dumping signal
 * writes none, and its exit status has no core flag). USER_NOTIF is
 * never offered (section 7). R7: TRACE hands the decision to a tracer.
 */


#include "renguin.h"
#include "linux_defs.h"

#include <KernelExport.h>
#include <OS.h>

#include <stdlib.h>
#include <string.h>

#include <AutoDeleter.h>

#include <arch/x86/64/iframe.h>
#include <kernel.h>
#include <ksignal.h>
#include <team.h>
#include <thread.h>
#include <util/AutoLock.h>
#include <util/ThreadAutoLock.h>

#include <signal.h>
#include <sys/wait.h>


// prctl() options (include/uapi/linux/prctl.h)
#define LX_PR_GET_SECCOMP			21
#define LX_PR_SET_SECCOMP			22
#define LX_PR_SET_NO_NEW_PRIVS		38
#define LX_PR_GET_NO_NEW_PRIVS		39

// seccomp() operations (include/uapi/linux/seccomp.h)
#define LX_SECCOMP_SET_MODE_STRICT	0
#define LX_SECCOMP_SET_MODE_FILTER	1
#define LX_SECCOMP_GET_ACTION_AVAIL	2
#define LX_SECCOMP_GET_NOTIF_SIZES	3

// SECCOMP_SET_MODE_FILTER flags
#define LX_SECCOMP_FILTER_FLAG_TSYNC				(1u << 0)
#define LX_SECCOMP_FILTER_FLAG_LOG					(1u << 1)
#define LX_SECCOMP_FILTER_FLAG_SPEC_ALLOW			(1u << 2)
#define LX_SECCOMP_FILTER_FLAG_NEW_LISTENER			(1u << 3)
#define LX_SECCOMP_FILTER_FLAG_TSYNC_ESRCH			(1u << 4)
#define LX_SECCOMP_FILTER_FLAG_WAIT_KILLABLE_RECV	(1u << 5)

// Filter return values
#define LX_SECCOMP_RET_KILL_PROCESS	0x80000000u
#define LX_SECCOMP_RET_KILL_THREAD	0x00000000u
#define LX_SECCOMP_RET_TRAP			0x00030000u
#define LX_SECCOMP_RET_ERRNO		0x00050000u
#define LX_SECCOMP_RET_USER_NOTIF	0x7fc00000u
#define LX_SECCOMP_RET_TRACE		0x7ff00000u
#define LX_SECCOMP_RET_LOG			0x7ffc0000u
#define LX_SECCOMP_RET_ALLOW		0x7fff0000u
#define LX_SECCOMP_RET_ACTION_FULL	0xffff0000u
#define LX_SECCOMP_RET_DATA			0x0000ffffu

#define LX_MAX_ERRNO				4095
#define LX_AUDIT_ARCH_X86_64		0xc000003eu
#define LX_CAP_SYS_ADMIN			21

// classic BPF (include/uapi/linux/bpf_common.h, filter.h)
#define BPF_LD		0x00
#define BPF_LDX		0x01
#define BPF_ST		0x02
#define BPF_STX		0x03
#define BPF_ALU		0x04
#define BPF_JMP		0x05
#define BPF_RET		0x06
#define BPF_MISC	0x07
#define BPF_W		0x00
#define BPF_H		0x08
#define BPF_B		0x10
#define BPF_IMM		0x00
#define BPF_ABS		0x20
#define BPF_IND		0x40
#define BPF_MEM		0x60
#define BPF_LEN		0x80
#define BPF_MSH		0xa0
#define BPF_ADD		0x00
#define BPF_SUB		0x10
#define BPF_MUL		0x20
#define BPF_DIV		0x30
#define BPF_OR		0x40
#define BPF_AND		0x50
#define BPF_LSH		0x60
#define BPF_RSH		0x70
#define BPF_NEG		0x80
#define BPF_MOD		0x90
#define BPF_XOR		0xa0
#define BPF_JA		0x00
#define BPF_JEQ		0x10
#define BPF_JGT		0x20
#define BPF_JGE		0x30
#define BPF_JSET	0x40
#define BPF_K		0x00
#define BPF_X		0x08
#define BPF_A		0x10
#define BPF_TAX		0x00
#define BPF_TXA		0x80
#define BPF_OP(code)	((code) & 0xf0)

#define BPF_MAXINSNS		4096
#define BPF_MEMWORDS		16
#define MAX_INSNS_PER_PATH	32768
	// Linux's (1 << 18) / sizeof(struct sock_filter)

// The calls strict mode allows: Linux's mode1_syscalls for x86-64
// (__NR_seccomp_read, _write, _exit, _sigreturn). exit_group is not one of
// them.
static const int kStrictModeCalls[] = {
	0,		// read
	1,		// write
	60,		// exit
	15,		// rt_sigreturn
};


struct linux_sock_filter {
	uint16	code;
	uint8	jt;
	uint8	jf;
	uint32	k;
};
static_assert(sizeof(linux_sock_filter) == 8, "Linux ABI");

struct linux_sock_fprog {
	uint16	len;
	uint16	__pad[3];
	uint64	filter;
};
static_assert(sizeof(linux_sock_fprog) == 16, "Linux ABI");

// struct seccomp_data (section 3.4)
struct linux_seccomp_data {
	int32	nr;
	uint32	arch;
	uint64	instruction_pointer;
	uint64	args[6];
};
static_assert(sizeof(linux_seccomp_data) == 64, "Linux ABI");

struct linux_seccomp_notif_sizes {
	uint16	seccomp_notif;
	uint16	seccomp_notif_resp;
	uint16	seccomp_data;
};


struct renguin_seccomp_filter {
	int32		refs;
	renguin_seccomp_filter* prev;	// the older filter (a reference), or NULL
	uint32		count;				// filters on the chain, this one included
	uint32		path_insns;			// Linux's chain length up to and with
									// this filter: its converted length + 4,
									// plus the older filters'
	bool		log;				// SECCOMP_FILTER_FLAG_LOG
	uint16		length;
	linux_sock_filter insns[];		// as seccomp_check_filter() left them
};


// #pragma mark - chains


static void
filter_acquire(renguin_seccomp_filter* filter)
{
	if (filter != NULL)
		atomic_add(&filter->refs, 1);
}


//! Releases a reference; frees the filters whose last one it was, without
//! recursion (a chain may hold thousands).
static void
filter_put(renguin_seccomp_filter* filter)
{
	while (filter != NULL && atomic_add(&filter->refs, -1) == 1) {
		renguin_seccomp_filter* prev = filter->prev;
		free(filter);
		filter = prev;
	}
}


void
renguin_confinement_copy(renguin_confinement* to,
	const renguin_confinement* from)
{
	filter_acquire(from->filter);
	*to = *from;
}


void
renguin_confinement_put(renguin_confinement* confinement)
{
	renguin_seccomp_filter* filter = confinement->filter;
	confinement->filter = NULL;
	filter_put(filter);
}


static renguin_confinement
no_confinement()
{
	renguin_confinement confinement;
	confinement.seccomp_mode = RENGUIN_SECCOMP_MODE_DISABLED;
	confinement.no_new_privs = false;
	confinement.namespaced = false;
	confinement.filter = NULL;
	return confinement;
}


/*!	The calling thread's confinement. Its chain pointer is borrowed: the
	thread itself, or TSYNC (R1c), replaces the chain only by one it is an
	ancestor of, which holds a reference to it, so it stays valid while the
	thread runs. Without the team's lock, another thread's TSYNC may change
	the fields while they are read; only renguin_current_confinement_copy()
	gives a consistent copy to store.
*/
renguin_confinement
renguin_current_confinement()
{
	Thread* thread = thread_get_current_thread();
	renguin_thread* data = (renguin_thread*)thread->personality_data;
	if (data != NULL)
		return data->confinement;
	renguin_team* teamData = (renguin_team*)thread->team->personality_data;
	if (teamData != NULL)
		return teamData->initial_confinement;
	return no_confinement();
}


/*!	A consistent copy of the calling thread's confinement, with a reference
	to its chain (give it up with renguin_confinement_put()): read under
	the team's lock, which TSYNC writes it under (section 3.6). The caller
	must not hold that lock.
*/
void
renguin_current_confinement_copy(renguin_confinement* to)
{
	Thread* thread = thread_get_current_thread();
	renguin_team* teamData = (renguin_team*)thread->team->personality_data;
	if (teamData == NULL) {
		*to = no_confinement();
		return;
	}
	MutexLocker locker(teamData->lock);
	const renguin_confinement current = renguin_current_confinement();
	renguin_confinement_copy(to, &current);
}


//! The confinement of thread \a thread (<= 0: the main thread) in
//! \a teamData; teamData->lock must be held.
static void
thread_confinement_locked(Team* team, renguin_team* teamData,
	thread_id thread, bool self, renguin_confinement* confinement,
	uint32* filterCount)
{
	const renguin_confinement* found = NULL;
	Thread* current = thread_get_current_thread();
	if (self && thread == current->id) {
		renguin_thread* data = (renguin_thread*)current->personality_data;
		found = data != NULL ? &data->confinement
			: &teamData->initial_confinement;
	} else {
		for (renguin_thread* data = teamData->threads; data != NULL;
				data = data->next) {
			if (data->id == thread) {
				found = &data->confinement;
				break;
			}
		}
		// a thread without data of its own yet
		if (found == NULL)
			found = &teamData->initial_confinement;
	}
	*confinement = *found;
	confinement->filter = NULL;
	*filterCount = found->filter != NULL ? found->filter->count : 0;
}


/*!	/proc/<pid>/status and /proc/<pid>/task/<tid>/status ("NoNewPrivs:",
	"Seccomp:", "Seccomp_filters:"). A thread of the calling team, as
	before; since fix/seccomp-status-visible (R7 is in) also another
	team's, for a reader that passes the ptrace read check
	(renguin_may_read_team(), Linux's PTRACE_MODE_READ_FSCREDS). Linux
	shows these lines to every reader of the world-readable file; Renguin
	keeps them from a reader without that access (the stricter side,
	section 7). Another team's data is read as renguin_seccomp_may_trace()
	reads it: under its Team's lock, which keeps its data (exec and exit
	take it away under that lock), with the data lock only tried (its
	thread list changes under it, and renguin_team_threads_free() takes it
	before it frees the list); a contended or dying team is retried, then
	left out. The returned filter pointer is NULL.
*/
bool
renguin_thread_confinement(team_id team, thread_id thread,
	renguin_confinement* confinement, uint32* filterCount)
{
	Thread* current = thread_get_current_thread();
	if (current->team->id == team) {
		renguin_team* teamData
			= (renguin_team*)current->team->personality_data;
		if (teamData == NULL)
			return false;
		if (thread <= 0) {
			// /proc/<pid>/status is the main thread's, as Linux's is the
			// thread group leader's
			if (current->team->main_thread == NULL)
				return false;
			thread = current->team->main_thread->id;
		}
		MutexLocker locker(teamData->lock);
		thread_confinement_locked(current->team, teamData, thread, true,
			confinement, filterCount);
		return true;
	}

	if (!renguin_may_read_team(team))
		return false;
	Team* target = Team::Get(team);
	if (target == NULL)
		return false;
	BReference<Team> reference(target, true);
	for (int attempt = 0; attempt < 100; attempt++) {
		TeamLocker teamLocker(target);
		renguin_team* teamData = (renguin_team*)target->personality_data;
		if (teamData == NULL || target->state >= TEAM_STATE_SHUTDOWN)
			return false;
		thread_id wanted = thread;
		if (wanted <= 0) {
			if (target->main_thread == NULL)
				return false;
			wanted = target->main_thread->id;
		}
		if (mutex_trylock(&teamData->lock) == B_OK) {
			MutexLocker locker(teamData->lock, true);
			thread_confinement_locked(target, teamData, wanted, false,
				confinement, filterCount);
			return true;
		}
		teamLocker.Unlock();
		snooze(1000);
	}
	return false;
}


// #pragma mark - logging


/*!	Rule 2.6: at most 10 messages in 5 seconds, for all teams together, as
	the kernel's printk_ratelimit() bounds Linux's audit_seccomp() output
	when no audit daemon runs.
*/
static bool
log_allowed()
{
	static int64 sWindowStart = 0;
	static int32 sInWindow = 0;
	bigtime_t now = system_time();
	int64 start = atomic_get64(&sWindowStart);
	if (now - start > 5000000
		&& atomic_test_and_set64(&sWindowStart, now, start) == start) {
		atomic_set(&sInWindow, 0);
	}
	return atomic_add(&sInWindow, 1) < 10;
}


static const char*
action_name(uint32 action)
{
	switch (action) {
		case LX_SECCOMP_RET_KILL_PROCESS:	return "kill_process";
		case LX_SECCOMP_RET_KILL_THREAD:	return "kill_thread";
		case LX_SECCOMP_RET_TRAP:			return "trap";
		case LX_SECCOMP_RET_ERRNO:			return "errno";
		case LX_SECCOMP_RET_USER_NOTIF:		return "user_notif";
		case LX_SECCOMP_RET_TRACE:			return "trace";
		case LX_SECCOMP_RET_LOG:			return "log";
		case LX_SECCOMP_RET_ALLOW:			return "allow";
	}
	return "unknown (kill_process)";
}


/*!	The team's name for a log line: the program's file name, which the
	program chooses (R1c, review of PR 79). Bytes outside printable ASCII,
	and the backslash, become "\xNN", so a name cannot forge or break up
	log lines (Linux's audit_log_untrustedstring() hex-encodes such a name
	instead).
*/
static void
escaped_team_name(Team* team, char* buffer, size_t size)
{
	char name[B_OS_NAME_LENGTH];
	strlcpy(name, team->Name(), sizeof(name));
	static const char kHex[] = "0123456789abcdef";
	size_t out = 0;
	for (size_t i = 0; name[i] != '\0' && out + 5 <= size; i++) {
		const uint8 c = (uint8)name[i];
		if (c >= 0x20 && c < 0x7f && c != '\\') {
			buffer[out++] = (char)c;
			continue;
		}
		buffer[out++] = '\\';
		buffer[out++] = 'x';
		buffer[out++] = kHex[c >> 4];
		buffer[out++] = kHex[c & 0xf];
	}
	buffer[out] = '\0';
}


//! Linux's audit_seccomp() line, to syslog, rate-limited.
static void
log_action(Thread* thread, const linux_seccomp_data& data, uint32 result)
{
	if (!log_allowed())
		return;
	char name[B_OS_NAME_LENGTH * 4 + 1];
	escaped_team_name(thread->team, name, sizeof(name));
	dprintf("renguin: seccomp: team %" B_PRId32 " thread %" B_PRId32
		" (%s): system call %" B_PRId32 " at %#" B_PRIx64 ": %s (%#"
		B_PRIx32 ")\n", thread->team->id, thread->id, name,
		data.nr, data.instruction_pointer,
		action_name(result & LX_SECCOMP_RET_ACTION_FULL), result);
}


// #pragma mark - ending threads and teams


/*!	A call the thread's seccomp mode does not allow: the thread ends as if
	by SIGKILL, before the call runs (Linux's do_exit(SIGKILL) in
	__secure_computing_strict()). A thread other than the main thread ends
	alone, as on Linux: its robust futexes and its clear-TID word are
	released as for exit(). The main thread's end ends the team on Haiku,
	so for it the team is killed with SIGKILL: its parent sees SIGKILL, as
	a Linux parent does once the process is gone. (The other threads end
	with it; Linux would let them run on. Renguin already has that
	deviation for exit() of the main thread, see renguin_thread_exit().)
*/
static void
seccomp_kill(Thread* thread, int number, const char* mode)
{
	// rule 2.6: rate-limited
	if (log_allowed()) {
		dprintf("renguin: team %" B_PRId32 " thread %" B_PRId32 ": seccomp "
			"%s mode: system call %d is not allowed, the thread is killed\n",
			thread->team->id, thread->id, mode, number);
	}

	Team* team = thread->team;
	if (thread != team->main_thread) {
		// The thread ends on its way back to userland (_user_exit_thread()
		// returns, as for exit()), before any user instruction.
		renguin_thread_exit(SIGKILL);
		return;
	}

	Signal signal(SIGKILL, SI_USER, B_OK, team->id);
	send_signal_to_team_id(team->id, signal, 0);
		// handled on the way back to userland, before any user instruction
}


/*!	KILL_PROCESS (and an unknown action, and a filter mode without a
	chain): every thread of the team ends, and the parent sees SIGSYS, as
	after Linux's force_sig_seccomp(..., true). The exit status is set
	first (the kernel keeps the first one set, see handle_signals()), then
	a SIGKILL that nothing can catch ends the team on the way back to
	userland, before any user instruction. No core file is written yet
	(R1c, section 6.3), so the status has no core flag.
*/
static void
kill_team_sigsys(Thread* thread)
{
	Team* team = thread->team;
	team->Lock();
	if (!team->exit.initialized) {
		team->exit.reason = CLD_KILLED;
		team->exit.signal = SIGSYS;
		team->exit.signaling_user = team->real_uid;
		team->exit.status = 0;
		team->exit.initialized = true;
	}
	team->Unlock();

	Signal signal(SIGKILL, SI_USER, B_OK, team->id);
	send_signal_to_team_id(team->id, signal, 0);
}


/*!	KILL_THREAD: the calling thread ends as by SIGSYS (Linux's
	do_exit(SIGSYS)). As for strict mode, the main thread's end ends the
	team on Haiku, so for it the team ends with SIGSYS, which is what Linux
	does when the thread is the last one.
*/
static void
kill_thread_sigsys(Thread* thread)
{
	if (thread != thread->team->main_thread) {
		renguin_thread_exit(SIGSYS);
			// frees the thread's data: nothing may use it afterwards
		return;
	}
	kill_team_sigsys(thread);
}


/*!	TRAP (section 3.5): the call does not run; rax is set back to the call
	number (syscall_rollback()), and a SIGSYS is forced on the thread with
	si_code SYS_SECCOMP, si_errno the action's data, si_call_addr the
	address after the syscall instruction, si_syscall the number and
	si_arch the arch (siginfo_from_haiku() turns RENGUIN_SI_SECCOMP into
	them). As Linux's force_sig_info_to_task(..., HANDLER_CURRENT): if
	SIGSYS is blocked or ignored, its action is reset to the default, and
	it is unblocked, so it ends the team. The handler's changes to the
	frame are what rt_sigreturn restores.
*/
static void
force_sigsys(Thread* thread, iframe* frame, const linux_seccomp_data& data,
	uint32 result)
{
	frame->ax = frame->orig_rax;

	Team* team = thread->team;
	{
		TeamLocker teamLocker(team);
		struct sigaction& action = team->SignalActionFor(SIGSYS);
		InterruptsSpinLocker locker(team->signal_lock);
		bool blocked = (thread->sig_block_mask & SIGNAL_TO_MASK(SIGSYS)) != 0;
		if (blocked || action.sa_handler == SIG_IGN) {
			action.sa_handler = SIG_DFL;
			if (blocked)
				thread->sig_block_mask &= ~SIGNAL_TO_MASK(SIGSYS);
		}
	}

	Signal signal(SIGSYS, RENGUIN_SI_SECCOMP,
		(int32)(result & LX_SECCOMP_RET_DATA), team->id);
	signal.SetAddress((void*)(addr_t)data.instruction_pointer);
	signal.SetStatus(data.nr);
	union sigval value;
	value.sival_ptr = (void*)(addr_t)data.arch;
	signal.SetUserValue(value);
	if (send_signal_to_thread(thread, signal,
			SIGNAL_FLAG_QUEUING_REQUIRED | B_DO_NOT_RESCHEDULE) != B_OK) {
		// No room for the signal's information: never let the program go
		// on as if the call had run (rule 2.1).
		kill_team_sigsys(thread);
	}
}


// #pragma mark - the checker (install time, section 3.3)


//! net/core/filter.c chk_code_allowed()
static bool
code_allowed(uint16 code)
{
	switch (code) {
		case BPF_ALU | BPF_ADD | BPF_K: case BPF_ALU | BPF_ADD | BPF_X:
		case BPF_ALU | BPF_SUB | BPF_K: case BPF_ALU | BPF_SUB | BPF_X:
		case BPF_ALU | BPF_MUL | BPF_K: case BPF_ALU | BPF_MUL | BPF_X:
		case BPF_ALU | BPF_DIV | BPF_K: case BPF_ALU | BPF_DIV | BPF_X:
		case BPF_ALU | BPF_MOD | BPF_K: case BPF_ALU | BPF_MOD | BPF_X:
		case BPF_ALU | BPF_AND | BPF_K: case BPF_ALU | BPF_AND | BPF_X:
		case BPF_ALU | BPF_OR | BPF_K: case BPF_ALU | BPF_OR | BPF_X:
		case BPF_ALU | BPF_XOR | BPF_K: case BPF_ALU | BPF_XOR | BPF_X:
		case BPF_ALU | BPF_LSH | BPF_K: case BPF_ALU | BPF_LSH | BPF_X:
		case BPF_ALU | BPF_RSH | BPF_K: case BPF_ALU | BPF_RSH | BPF_X:
		case BPF_ALU | BPF_NEG:
		case BPF_LD | BPF_W | BPF_ABS: case BPF_LD | BPF_H | BPF_ABS:
		case BPF_LD | BPF_B | BPF_ABS: case BPF_LD | BPF_W | BPF_LEN:
		case BPF_LD | BPF_W | BPF_IND: case BPF_LD | BPF_H | BPF_IND:
		case BPF_LD | BPF_B | BPF_IND: case BPF_LD | BPF_IMM:
		case BPF_LD | BPF_MEM:
		case BPF_LDX | BPF_W | BPF_LEN: case BPF_LDX | BPF_B | BPF_MSH:
		case BPF_LDX | BPF_IMM: case BPF_LDX | BPF_MEM:
		case BPF_ST: case BPF_STX:
		case BPF_MISC | BPF_TAX: case BPF_MISC | BPF_TXA:
		case BPF_RET | BPF_K: case BPF_RET | BPF_A:
		case BPF_JMP | BPF_JA:
		case BPF_JMP | BPF_JEQ | BPF_K: case BPF_JMP | BPF_JEQ | BPF_X:
		case BPF_JMP | BPF_JGE | BPF_K: case BPF_JMP | BPF_JGE | BPF_X:
		case BPF_JMP | BPF_JGT | BPF_K: case BPF_JMP | BPF_JGT | BPF_X:
		case BPF_JMP | BPF_JSET | BPF_K: case BPF_JMP | BPF_JSET | BPF_X:
			return true;
	}
	return false;
}


static bool
is_conditional_jump(uint16 code)
{
	switch (code) {
		case BPF_JMP | BPF_JEQ | BPF_K: case BPF_JMP | BPF_JEQ | BPF_X:
		case BPF_JMP | BPF_JGE | BPF_K: case BPF_JMP | BPF_JGE | BPF_X:
		case BPF_JMP | BPF_JGT | BPF_K: case BPF_JMP | BPF_JGT | BPF_X:
		case BPF_JMP | BPF_JSET | BPF_K: case BPF_JMP | BPF_JSET | BPF_X:
			return true;
	}
	return false;
}


/*!	net/core/filter.c check_load_and_stores(): every read of M[k] follows
	a write of it on every path. Linux's algorithm, unchanged: a linear
	walk that carries the cells known to be written, intersected at each
	jump target with what every jump to it carried (a jump resets the
	walk's set, a return does not).
*/
static status_t
check_load_and_stores(const linux_sock_filter* filter, int length)
{
	uint16* masks = (uint16*)malloc(length * sizeof(uint16));
	if (masks == NULL)
		return B_NO_MEMORY;
	memset(masks, 0xff, length * sizeof(uint16));

	status_t status = B_OK;
	uint16 memvalid = 0;
	for (int pc = 0; pc < length && status == B_OK; pc++) {
		memvalid &= masks[pc];
		const linux_sock_filter& insn = filter[pc];
		switch (insn.code) {
			case BPF_ST:
			case BPF_STX:
				memvalid |= (uint16)(1 << insn.k);
				break;
			case BPF_LD | BPF_MEM:
			case BPF_LDX | BPF_MEM:
				if ((memvalid & (1 << insn.k)) == 0)
					status = B_BAD_VALUE;
				break;
			case BPF_JMP | BPF_JA:
				masks[pc + 1 + insn.k] &= memvalid;
				memvalid = 0xffff;
				break;
			default:
				if (is_conditional_jump(insn.code)) {
					masks[pc + 1 + insn.jt] &= memvalid;
					masks[pc + 1 + insn.jf] &= memvalid;
					memvalid = 0xffff;
				}
				break;
		}
	}
	free(masks);
	return status;
}


/*!	net/core/filter.c bpf_check_classic(), for a program of 1 to 4096
	instructions. Linux's check of ancillary loads (k >= SKF_AD_OFF) is
	left out: seccomp_check_filter() refuses every such load anyway, with
	the same EINVAL.
*/
static status_t
check_classic(const linux_sock_filter* filter, int length)
{
	for (int pc = 0; pc < length; pc++) {
		const linux_sock_filter& insn = filter[pc];
		if (!code_allowed(insn.code))
			return B_BAD_VALUE;
		switch (insn.code) {
			case BPF_ALU | BPF_DIV | BPF_K:
			case BPF_ALU | BPF_MOD | BPF_K:
				if (insn.k == 0)
					return B_BAD_VALUE;
				break;
			case BPF_ALU | BPF_LSH | BPF_K:
			case BPF_ALU | BPF_RSH | BPF_K:
				if (insn.k >= 32)
					return B_BAD_VALUE;
				break;
			case BPF_LD | BPF_MEM:
			case BPF_LDX | BPF_MEM:
			case BPF_ST:
			case BPF_STX:
				if (insn.k >= BPF_MEMWORDS)
					return B_BAD_VALUE;
				break;
			case BPF_JMP | BPF_JA:
				if (insn.k >= (uint32)(length - pc - 1))
					return B_BAD_VALUE;
				break;
			default:
				if (is_conditional_jump(insn.code)
					&& (pc + insn.jt + 1 >= length
						|| pc + insn.jf + 1 >= length)) {
					return B_BAD_VALUE;
				}
				break;
		}
	}

	uint16 last = filter[length - 1].code;
	if (last != (BPF_RET | BPF_K) && last != (BPF_RET | BPF_A))
		return B_BAD_VALUE;
	return check_load_and_stores(filter, length);
}


/*!	kernel/seccomp.c seccomp_check_filter(): the instructions seccomp
	allows, with its rewrites. A word load from struct seccomp_data must be
	aligned and inside it; it becomes BPF_LDX | BPF_W | BPF_ABS, which the
	interpreter reads as "A = the word at k of the data" (as Linux's
	converter does). The length loads become loads of 64. Everything else
	(non-word and packet-relative loads, BPF_MOD) is refused.
*/
static status_t
check_seccomp(linux_sock_filter* filter, int length)
{
	for (int pc = 0; pc < length; pc++) {
		linux_sock_filter& insn = filter[pc];
		switch (insn.code) {
			case BPF_LD | BPF_W | BPF_ABS:
				insn.code = BPF_LDX | BPF_W | BPF_ABS;
				if (insn.k >= sizeof(linux_seccomp_data) || (insn.k & 3) != 0)
					return B_BAD_VALUE;
				continue;
			case BPF_LD | BPF_W | BPF_LEN:
				insn.code = BPF_LD | BPF_IMM;
				insn.k = sizeof(linux_seccomp_data);
				continue;
			case BPF_LDX | BPF_W | BPF_LEN:
				insn.code = BPF_LDX | BPF_IMM;
				insn.k = sizeof(linux_seccomp_data);
				continue;
			case BPF_RET | BPF_K: case BPF_RET | BPF_A:
			case BPF_ALU | BPF_ADD | BPF_K: case BPF_ALU | BPF_ADD | BPF_X:
			case BPF_ALU | BPF_SUB | BPF_K: case BPF_ALU | BPF_SUB | BPF_X:
			case BPF_ALU | BPF_MUL | BPF_K: case BPF_ALU | BPF_MUL | BPF_X:
			case BPF_ALU | BPF_DIV | BPF_K: case BPF_ALU | BPF_DIV | BPF_X:
			case BPF_ALU | BPF_AND | BPF_K: case BPF_ALU | BPF_AND | BPF_X:
			case BPF_ALU | BPF_OR | BPF_K: case BPF_ALU | BPF_OR | BPF_X:
			case BPF_ALU | BPF_XOR | BPF_K: case BPF_ALU | BPF_XOR | BPF_X:
			case BPF_ALU | BPF_LSH | BPF_K: case BPF_ALU | BPF_LSH | BPF_X:
			case BPF_ALU | BPF_RSH | BPF_K: case BPF_ALU | BPF_RSH | BPF_X:
			case BPF_ALU | BPF_NEG:
			case BPF_LD | BPF_IMM: case BPF_LDX | BPF_IMM:
			case BPF_MISC | BPF_TAX: case BPF_MISC | BPF_TXA:
			case BPF_LD | BPF_MEM: case BPF_LDX | BPF_MEM:
			case BPF_ST: case BPF_STX:
			case BPF_JMP | BPF_JA:
			case BPF_JMP | BPF_JEQ | BPF_K: case BPF_JMP | BPF_JEQ | BPF_X:
			case BPF_JMP | BPF_JGE | BPF_K: case BPF_JMP | BPF_JGE | BPF_X:
			case BPF_JMP | BPF_JGT | BPF_K: case BPF_JMP | BPF_JGT | BPF_X:
			case BPF_JMP | BPF_JSET | BPF_K: case BPF_JMP | BPF_JSET | BPF_X:
				continue;
			default:
				return B_BAD_VALUE;
		}
	}
	return B_OK;
}


/*!	The length Linux's chain limit counts for a checked program: that of
	the program bpf_convert_filter() makes of it (seccomp_attach_filter()
	adds up prog->len, which bpf_migrate_filter() set to the converted
	length). That is a 3-instruction prologue (A = 0, X = 0, the context
	register), then 1 per instruction, except a return of a constant (2),
	a division by X (5: the check for X == 0 and its "return 0"), and a
	conditional jump: 1 when its false branch is the next instruction (or,
	for JEQ, JGT and JGE, its true branch), else 2, plus 1 when it compares
	with a constant that is negative as an int.
*/
static uint32
converted_length(const linux_sock_filter* filter, int length)
{
	uint32 total = 3;
	for (int pc = 0; pc < length; pc++) {
		const linux_sock_filter& insn = filter[pc];
		if (insn.code == (BPF_RET | BPF_K))
			total += 2;
		else if (insn.code == (BPF_ALU | BPF_DIV | BPF_X))
			total += 5;
		else if (is_conditional_jump(insn.code)) {
			if ((insn.code & BPF_X) == 0 && (int32)insn.k < 0)
				total++;
			if (insn.jf == 0
				|| (insn.jt == 0 && BPF_OP(insn.code) != BPF_JSET)) {
				total++;
			} else
				total += 2;
		} else
			total++;
	}
	return total;
}


// #pragma mark - the interpreter (run time, section 3.3)


/*!	Runs one checked program on \a data, with the semantics of Linux's
	converted program: A and X start at 0, arithmetic is 32-bit unsigned,
	a shift by X shifts by X & 31, a division by X == 0 returns 0
	(KILL_THREAD). The checker has proved every bound; the interpreter
	checks them again and returns KILL_PROCESS if one fails (rule 2.1).
	Jumps only go forward, so it ends after at most length steps.
*/
static uint32
run_filter(const renguin_seccomp_filter* filter,
	const linux_seccomp_data* data)
{
	const linux_sock_filter* insns = filter->insns;
	const uint32 length = filter->length;
	uint32 A = 0, X = 0;
	uint32 M[BPF_MEMWORDS];
	memset(M, 0, sizeof(M));
	const uint8* bytes = (const uint8*)data;

	for (uint32 pc = 0; pc < length; pc++) {
		const linux_sock_filter& insn = insns[pc];
		const uint32 k = insn.k;
		switch (insn.code) {
			case BPF_LDX | BPF_W | BPF_ABS:
				// seccomp_check_filter()'s rewrite: A = the data's word at k
				if (k > sizeof(*data) - 4 || (k & 3) != 0)
					return LX_SECCOMP_RET_KILL_PROCESS;
				memcpy(&A, bytes + k, 4);
				break;
			case BPF_LD | BPF_IMM:
				A = k;
				break;
			case BPF_LDX | BPF_IMM:
				X = k;
				break;
			case BPF_LD | BPF_MEM:
				if (k >= BPF_MEMWORDS)
					return LX_SECCOMP_RET_KILL_PROCESS;
				A = M[k];
				break;
			case BPF_LDX | BPF_MEM:
				if (k >= BPF_MEMWORDS)
					return LX_SECCOMP_RET_KILL_PROCESS;
				X = M[k];
				break;
			case BPF_ST:
				if (k >= BPF_MEMWORDS)
					return LX_SECCOMP_RET_KILL_PROCESS;
				M[k] = A;
				break;
			case BPF_STX:
				if (k >= BPF_MEMWORDS)
					return LX_SECCOMP_RET_KILL_PROCESS;
				M[k] = X;
				break;
			case BPF_MISC | BPF_TAX:
				X = A;
				break;
			case BPF_MISC | BPF_TXA:
				A = X;
				break;

			case BPF_ALU | BPF_ADD | BPF_K:	A += k; break;
			case BPF_ALU | BPF_ADD | BPF_X:	A += X; break;
			case BPF_ALU | BPF_SUB | BPF_K:	A -= k; break;
			case BPF_ALU | BPF_SUB | BPF_X:	A -= X; break;
			case BPF_ALU | BPF_MUL | BPF_K:	A *= k; break;
			case BPF_ALU | BPF_MUL | BPF_X:	A *= X; break;
			case BPF_ALU | BPF_DIV | BPF_K:
				if (k == 0)
					return LX_SECCOMP_RET_KILL_PROCESS;
				A /= k;
				break;
			case BPF_ALU | BPF_DIV | BPF_X:
				if (X == 0)
					return 0;
				A /= X;
				break;
			case BPF_ALU | BPF_AND | BPF_K:	A &= k; break;
			case BPF_ALU | BPF_AND | BPF_X:	A &= X; break;
			case BPF_ALU | BPF_OR | BPF_K:	A |= k; break;
			case BPF_ALU | BPF_OR | BPF_X:	A |= X; break;
			case BPF_ALU | BPF_XOR | BPF_K:	A ^= k; break;
			case BPF_ALU | BPF_XOR | BPF_X:	A ^= X; break;
			case BPF_ALU | BPF_LSH | BPF_K:
				if (k >= 32)
					return LX_SECCOMP_RET_KILL_PROCESS;
				A <<= k;
				break;
			case BPF_ALU | BPF_LSH | BPF_X:	A <<= (X & 31); break;
			case BPF_ALU | BPF_RSH | BPF_K:
				if (k >= 32)
					return LX_SECCOMP_RET_KILL_PROCESS;
				A >>= k;
				break;
			case BPF_ALU | BPF_RSH | BPF_X:	A >>= (X & 31); break;
			case BPF_ALU | BPF_NEG:			A = 0u - A; break;

			case BPF_JMP | BPF_JA:
				if (k >= length - pc - 1)
					return LX_SECCOMP_RET_KILL_PROCESS;
				pc += k;
				break;
			case BPF_JMP | BPF_JEQ | BPF_K:
			case BPF_JMP | BPF_JEQ | BPF_X:
			case BPF_JMP | BPF_JGT | BPF_K:
			case BPF_JMP | BPF_JGT | BPF_X:
			case BPF_JMP | BPF_JGE | BPF_K:
			case BPF_JMP | BPF_JGE | BPF_X:
			case BPF_JMP | BPF_JSET | BPF_K:
			case BPF_JMP | BPF_JSET | BPF_X:
			{
				const uint32 operand = (insn.code & BPF_X) != 0 ? X : k;
				bool taken;
				switch (BPF_OP(insn.code)) {
					case BPF_JEQ:	taken = A == operand; break;
					case BPF_JGT:	taken = A > operand; break;
					case BPF_JGE:	taken = A >= operand; break;
					default:		taken = (A & operand) != 0; break;
				}
				const uint32 offset = taken ? insn.jt : insn.jf;
				if (offset >= length - pc - 1)
					return LX_SECCOMP_RET_KILL_PROCESS;
				pc += offset;
				break;
			}

			case BPF_RET | BPF_K:
				return k;
			case BPF_RET | BPF_A:
				return A;

			default:
				// not a checked program (rule 2.1)
				return LX_SECCOMP_RET_KILL_PROCESS;
		}
	}
	// The checker requires a return as the last instruction.
	return LX_SECCOMP_RET_KILL_PROCESS;
}


/*!	seccomp_run_filters(): every filter, newest first; the lowest action,
	compared as a signed 32-bit value (ACTION_ONLY()), wins, and on a tie
	the first one found (the newest) gives the data. \a _match is the
	filter that gave the result, or NULL for ALLOW.
*/
static uint32
run_filters(const renguin_seccomp_filter* chain,
	const linux_seccomp_data* data, const renguin_seccomp_filter** _match)
{
	uint32 result = LX_SECCOMP_RET_ALLOW;
	*_match = NULL;
	for (const renguin_seccomp_filter* filter = chain; filter != NULL;
			filter = filter->prev) {
		uint32 current = run_filter(filter, data);
		if ((int32)(current & LX_SECCOMP_RET_ACTION_FULL)
				< (int32)(result & LX_SECCOMP_RET_ACTION_FULL)) {
			result = current;
			*_match = filter;
		}
	}
	return result;
}


// #pragma mark - the entry check


/*!	The filter mode part of the entry check (__seccomp_filter()). Returns
	whether the call runs; when it does not, rax holds what the thread
	sees, or the thread or its team is being killed.
*/
static bool
filter_check(Thread* thread, iframe* frame, int number)
{
	// The chain, read after the mode (the caller's acquire load). A thread
	// that sees the filter mode but no chain ends its team, as Linux's
	// seccomp_run_filters() answers KILL_PROCESS then (section 3.6).
	renguin_thread* threadData = (renguin_thread*)thread->personality_data;
	const renguin_seccomp_filter* chain = NULL;
	if (threadData != NULL) {
		chain = __atomic_load_n(&threadData->confinement.filter,
			__ATOMIC_ACQUIRE);
	} else {
		renguin_team* teamData = (renguin_team*)thread->team->personality_data;
		if (teamData != NULL) {
			// TSYNC (R1c) may set it, as a thread's own one
			chain = __atomic_load_n(&teamData->initial_confinement.filter,
				__ATOMIC_ACQUIRE);
		}
	}

	// section 3.4
	linux_seccomp_data data;
	data.nr = number;
	// R13b: AUDIT_ARCH_I386 and ebx...ebp for an i386 call (int $0x80 of
	// an i386 program), as Linux's populate_seccomp_data() for a compat
	// task; the filter sees the i386 number (section 3.4)
	renguin_thread* callData = (renguin_thread*)thread->personality_data;
	data.arch = renguin_call_audit_arch(callData);
	data.instruction_pointer = frame->ip;
	uint64 arguments[6];
	renguin_frame_syscall_args(callData, frame, arguments);
	for (int i = 0; i < 6; i++)
		data.args[i] = arguments[i];

	if (chain == NULL) {
		log_action(thread, data, LX_SECCOMP_RET_KILL_PROCESS);
		frame->ax = (uint64)-LX_ENOSYS;
		kill_team_sigsys(thread);
		return false;
	}

	const renguin_seccomp_filter* match;
	const uint32 result = run_filters(chain, &data, &match);
	const bool requested = match != NULL && match->log;

	switch (result & LX_SECCOMP_RET_ACTION_FULL) {
		case LX_SECCOMP_RET_ALLOW:
			return true;
		case LX_SECCOMP_RET_LOG:
			log_action(thread, data, result);
			return true;

		case LX_SECCOMP_RET_ERRNO:
		{
			uint32 error = result & LX_SECCOMP_RET_DATA;
			if (error > LX_MAX_ERRNO)
				error = LX_MAX_ERRNO;
			frame->ax = (uint64)-(int64)error;
			if (requested)
				log_action(thread, data, result);
			return false;
		}

		case LX_SECCOMP_RET_TRAP:
			if (requested)
				log_action(thread, data, result);
			force_sigsys(thread, frame, data, result);
			return false;

		case LX_SECCOMP_RET_TRACE:
		{
			// R7: a tracer with PTRACE_O_TRACESECCOMP decides
			// (PTRACE_EVENT_SECCOMP, the data as the event message); it
			// may skip the call (orig_rax -1, rax its result) or change
			// it, and the filters run again for what it named (Linux
			// 4.8's recheck_after_trace, without a second TRACE stop).
			// Without such a tracer: ENOSYS (section 3.5).
			if (requested)
				log_action(thread, data, result);
			frame->ax = (uint64)-LX_ENOSYS;
			if (!renguin_ptrace_seccomp_stop(frame,
					result & LX_SECCOMP_RET_DATA)) {
				return false;
			}
			int traced = (int)frame->orig_rax;
			if (traced == -1)
				return false;
			data.nr = traced;
			data.args[0] = frame->di;
			data.args[1] = frame->si;
			data.args[2] = frame->dx;
			data.args[3] = frame->r10;
			data.args[4] = frame->r8;
			data.args[5] = frame->r9;
			uint32 again = run_filters(chain, &data, &match)
				& LX_SECCOMP_RET_ACTION_FULL;
			if (again == LX_SECCOMP_RET_ALLOW || again == LX_SECCOMP_RET_LOG
				|| again == LX_SECCOMP_RET_TRACE) {
				return true;
			}
			// anything else: as the filters say, once more
			return filter_check(thread, frame, traced);
		}
		case LX_SECCOMP_RET_USER_NOTIF:
			// Never installed, as no listener can be made; a hand-made
			// program that returns it gets what Linux answers without a
			// listener.
			frame->ax = (uint64)-LX_ENOSYS;
			if (requested)
				log_action(thread, data, result);
			return false;

		case LX_SECCOMP_RET_KILL_THREAD:
			log_action(thread, data, result);
			frame->ax = (uint64)-LX_ENOSYS;
			kill_thread_sigsys(thread);
			return false;

		case LX_SECCOMP_RET_KILL_PROCESS:
		default:
			// an unknown action acts as KILL_PROCESS (Linux's default:)
			log_action(thread, data, result);
			frame->ax = (uint64)-LX_ENOSYS;
			kill_team_sigsys(thread);
			return false;
	}
}


bool
renguin_seccomp_check(Thread* thread, iframe* frame, int number, uint8 mode)
{
	if (mode == RENGUIN_SECCOMP_MODE_FILTER)
		return filter_check(thread, frame, number);

	frame->ax = (uint64)-LX_ENOSYS;
	if (mode == RENGUIN_SECCOMP_MODE_STRICT) {
		for (size_t i = 0; i < B_COUNT_OF(kStrictModeCalls); i++) {
			if (number == kStrictModeCalls[i])
				return true;
		}
		seccomp_kill(thread, number, "strict");
		return false;
	}

	// Any other value is a state Renguin cannot represent: fail closed
	// (rule 2.1).
	seccomp_kill(thread, number, "unknown");
	return false;
}


/*!	foreign_personality_module_info::native_exec_allowed(): the kernel is
	about to start a program no personality claimed (a native one) in
	\a team, a Linux team, from its exec'ing thread. A thread with a
	seccomp mode or no_new_privs may exec only Linux programs (section
	6.2), so for it the answer is no, and the exec fails: past its point of
	no return, the team ends as by SIGSEGV (renguin_exec_refused()). This
	covers every way foreign_personality_exec() can decide not to ask, or
	not to be answered by, renguin_probe(): an empty or unreadable file, a
	failed open, a path that no longer normalizes (review of PR 76: the
	native runtime_loader then opened the path again by name, which a
	rename could point at a native program). Fail closed: a Linux team
	without its data, or a thread of another team, is refused too.
*/
bool
renguin_native_exec_allowed(Team* team)
{
	Thread* thread = thread_get_current_thread();
	if (thread->team != team || team->personality_data == NULL) {
		renguin_exec_refused(team, "no Renguin data");
		return false;
	}
	if (renguin_confined(renguin_current_confinement())) {
		renguin_exec_refused(team, "a confined thread");
		return false;
	}
	// R7: a native program cannot be traced (security model 5.1): the
	// team's threads are let go, and as a tracer its tracees
	renguin_ptrace_team_gone(team, false, false);
	return true;
}


/*!	A confined exec is refused past its point of no return (the old program
	is gone): the team ends as by SIGSEGV, as Linux's exec does with
	force_fatal_sig(SIGSEGV) after its point of no return, so the parent
	sees SIGSEGV. Rate-limited log (rule 2.6).
*/
void
renguin_exec_refused(Team* team, const char* why)
{
	static int32 sLogged = 0;
	if (atomic_add(&sLogged, 1) < 16) {
		dprintf("renguin: team %" B_PRId32 ": exec of a program that is "
			"not a Linux one refused (%s); the team ends with SIGSEGV\n",
			team->id, why);
	}
	team->Lock();
	if (!team->exit.initialized) {
		team->exit.reason = CLD_KILLED;
		team->exit.signal = SIGSEGV;
		team->exit.signaling_user = team->real_uid;
		team->exit.status = 0;
		team->exit.initialized = true;
	}
	team->Unlock();
}




// #pragma mark - the operations (section 3.2)


/*!	The calling thread's data, made if need be, and its team's: the
	operations below change the thread's confinement under the team's lock
	(section 3.6). NULL when there is no memory for the data.
*/
static renguin_thread*
thread_data_for_change(renguin_team** _teamData)
{
	renguin_thread* data = renguin_current_thread_data(true);
	renguin_team* teamData
		= (renguin_team*)thread_get_current_thread()->team->personality_data;
	if (data == NULL || teamData == NULL)
		return NULL;
	*_teamData = teamData;
	return data;
}


static int64
set_mode_strict()
{
	renguin_team* teamData;
	renguin_thread* data = thread_data_for_change(&teamData);
	if (data == NULL)
		return -LX_ENOMEM;
	MutexLocker locker(teamData->lock);
	// seccomp_may_assign_mode(): no change from one mode to another
	if (data->confinement.seccomp_mode != RENGUIN_SECCOMP_MODE_DISABLED
		&& data->confinement.seccomp_mode != RENGUIN_SECCOMP_MODE_STRICT) {
		return -LX_EINVAL;
	}
	__atomic_store_n(&data->confinement.seccomp_mode,
		(uint8)RENGUIN_SECCOMP_MODE_STRICT, __ATOMIC_RELEASE);
	return 0;
}


//! Linux's is_ancestor(): \a parent (NULL: none) is on \a child's chain.
static bool
is_ancestor(const renguin_seccomp_filter* parent,
	const renguin_seccomp_filter* child)
{
	if (parent == NULL)
		return true;
	for (; child != NULL; child = child->prev) {
		if (child == parent)
			return true;
	}
	return false;
}


//! Whether a thread confined as \a target is as confined as \a caller:
//! its seccomp mode is the caller's (or the caller has none) and its chain
//! descends from the caller's
static bool
confined_at_least(const renguin_confinement& caller,
	const renguin_confinement& target)
{
	if (caller.seccomp_mode == RENGUIN_SECCOMP_MODE_DISABLED)
		return true;
	if (target.seccomp_mode != caller.seccomp_mode)
		return false;
	return caller.seccomp_mode != RENGUIN_SECCOMP_MODE_FILTER
		|| is_ancestor(caller.filter, target.filter);
}


/*!	PR #103 review (finding 5): renguin_seccomp_may_trace() for a whole
	tracer team, TRACEME's parent: each of its threads' confinements (and
	its initial one) against each of \a target's. The callers hold
	\a tracer's Team lock; both data locks are only tried (-1: try again).
*/
int
renguin_seccomp_team_may_trace(Team* tracer, Team* target)
{
	renguin_team* tracerData = (renguin_team*)tracer->personality_data;
	renguin_team* targetData = (renguin_team*)target->personality_data;
	if (tracerData == NULL || targetData == NULL)
		return 0;
	if (mutex_trylock(&tracerData->lock) != B_OK)
		return -1;
	MutexLocker tracerLocker(tracerData->lock, true);
	if (tracerData != targetData && mutex_trylock(&targetData->lock) != B_OK)
		return -1;
	MutexLocker targetLocker(tracerData != targetData ? &targetData->lock
		: NULL, true);
	const renguin_confinement* tracers[1 + 64];
	int32 count = 0;
	tracers[count++] = &tracerData->initial_confinement;
	for (renguin_thread* thread = tracerData->threads;
			thread != NULL && count < 1 + 64; thread = thread->next) {
		tracers[count++] = &thread->confinement;
	}
	if (tracerData->threads != NULL && count == 1 + 64)
		return 0;		// more threads than checked: fail closed
	for (int32 i = 0; i < count; i++) {
		if (!confined_at_least(*tracers[i], targetData->initial_confinement))
			return 0;
		for (renguin_thread* thread = targetData->threads; thread != NULL;
				thread = thread->next) {
			if (!confined_at_least(*tracers[i], thread->confinement))
				return 0;
		}
	}
	return 1;
}


/*!	R7 (security model section 5.1, "Filters"): whether the calling thread
	may trace or reach team \a target. A thread with a seccomp mode only
	reaches a team every thread of which (and its initial confinement, for
	threads without data yet) has that mode and, in filter mode, a chain
	that descends from the caller's: a filtered tracer must not drive the
	system calls of a team with fewer filters. A thread without a mode may.
	The caller's chain is its own and stays alive; the target's chains are
	only compared under the target's data lock. The caller holds the target
	Team's lock (which keeps its data); the data lock is only tried, never
	waited for under it: -1 asks the caller to drop its lock and try again.
*/
int
renguin_seccomp_may_trace(Team* target)
{
	renguin_thread* data = renguin_current_thread_data(false);
	renguin_confinement caller;
	if (data != NULL)
		caller = data->confinement;
	else {
		renguin_team* own = renguin_current_team();
		if (own == NULL)
			return false;
		caller = own->initial_confinement;
	}
	if (caller.seccomp_mode == RENGUIN_SECCOMP_MODE_DISABLED)
		return 1;

	renguin_team* teamData = (renguin_team*)target->personality_data;
	if (teamData == NULL)
		return 0;
	if (mutex_trylock(&teamData->lock) != B_OK)
		return -1;
	MutexLocker locker(teamData->lock, true);
	if (!confined_at_least(caller, teamData->initial_confinement))
		return 0;
	for (renguin_thread* thread = teamData->threads; thread != NULL;
			thread = thread->next) {
		if (!confined_at_least(caller, thread->confinement))
			return 0;
	}
	return 1;
}


/*!	seccomp_can_sync_threads()'s test for one thread: TSYNC may set it to
	\a chain, the caller's chain before the new filter, if it has no mode,
	or is in filter mode on an ancestor of that chain. Strict mode, or a
	chain of its own (one the thread installed without TSYNC), is not.
	Fail closed: a mode without a chain, or no mode with one, is a state
	Renguin cannot represent.
*/
static bool
can_sync(const renguin_confinement& target,
	const renguin_seccomp_filter* chain)
{
	switch (target.seccomp_mode) {
		case RENGUIN_SECCOMP_MODE_DISABLED:
			return target.filter == NULL;
		case RENGUIN_SECCOMP_MODE_FILTER:
			return target.filter != NULL && is_ancestor(target.filter, chain);
	}
	return false;
}


/*!	seccomp_sync_threads() for one confinement: the caller's whole chain
	\a head, with a reference, and the caller's no_new_privs if it has it
	(so that a thread cannot set it up, filter itself and die to get round
	the rule), then filter mode. The chain is published before the mode
	(section 3.6). The reference given up never frees anything: can_sync()
	showed the old chain an ancestor of \a head, which holds it.
*/
static void
sync_confinement(renguin_confinement* target, renguin_seccomp_filter* head,
	bool noNewPrivs)
{
	filter_acquire(head);
	renguin_seccomp_filter* old = target->filter;
	__atomic_store_n(&target->filter, head, __ATOMIC_RELEASE);
	if (noNewPrivs)
		__atomic_store_n(&target->no_new_privs, true, __ATOMIC_RELAXED);
	if (target->seccomp_mode == RENGUIN_SECCOMP_MODE_DISABLED) {
		__atomic_store_n(&target->seccomp_mode,
			(uint8)RENGUIN_SECCOMP_MODE_FILTER, __ATOMIC_RELEASE);
	}
	filter_put(old);
}


/*!	seccomp_can_sync_threads(), under the team's lock: 0 if every other
	thread of the team can take the caller's chain, else the ID of the
	first that cannot (as the caller's PID namespace sees it: today the
	global ID, which is the Linux thread ID).

	The team's threads, as Renguin knows them: every thread with data of
	its own is on renguin_team::threads (clone() lists a thread's data
	before the thread exists, and copies its creator's confinement into it
	under this lock); a thread without data has the team's initial
	confinement, and that can only be the main thread after fork() or exec
	(R1b). The initial confinement is checked and set whether or not the
	main thread has data: it is an ancestor of every chain of the team, so
	the test always passes for it. A listed thread that does not exist yet
	(clone() before the thread is made, ID -1) has its creator's chain,
	and its creator is listed too: it is set, and its creator is tested.
*/
static thread_id
tsync_check_locked(Team* team, renguin_team* teamData,
	renguin_thread* caller)
{
	const renguin_seccomp_filter* chain = caller->confinement.filter;
	for (renguin_thread* data = teamData->threads; data != NULL;
			data = data->next) {
		if (data == caller || data->id < 0)
			continue;
		if (!can_sync(data->confinement, chain)) {
			// R1c review: only a thread that still exists in the team can
			// make TSYNC fail. Every Linux way a thread ends unlinks its
			// data (renguin_thread_exit(); a team's end and exec free the
			// whole list), but a native kill_thread() of one of its
			// threads (a native debugger, another native team) ends it
			// without Renguin: its data stays listed until the team ends,
			// and its chain must not stand for a live thread's.
			Thread* thread = Thread::Get(data->id);
			bool alive = thread != NULL && thread->team == team;
			if (thread != NULL)
				thread->ReleaseReference();
			if (alive)
				return data->id;
		}
	}
	if (!can_sync(teamData->initial_confinement, chain)) {
		Thread* mainThread = team->main_thread;
		return mainThread != NULL ? mainThread->id : -LX_ESRCH;
	}
	return 0;
}


//! seccomp_sync_threads(), under the team's lock, after the attach.
static void
tsync_locked(renguin_team* teamData, renguin_thread* caller)
{
	renguin_seccomp_filter* head = caller->confinement.filter;
	const bool noNewPrivs = caller->confinement.no_new_privs;
	for (renguin_thread* data = teamData->threads; data != NULL;
			data = data->next) {
		if (data != caller)
			sync_confinement(&data->confinement, head, noNewPrivs);
	}
	sync_confinement(&teamData->initial_confinement, head, noNewPrivs);
}


/*!	seccomp_set_mode_filter(), in Linux's order: the flags; the program's
	header (EFAULT); its length, 1 to 4096 (EINVAL); the install rule,
	no_new_privs or CAP_SYS_ADMIN (EACCES); a NULL program (EINVAL); the
	instructions (EFAULT); the checker (EINVAL); the mode (EINVAL over
	strict mode); the chain limit (ENOMEM); with TSYNC, the other threads
	(seccomp_attach_filter(): the ID of a thread that cannot take the new
	chain, or ESRCH with TSYNC_ESRCH; the filter is then not installed).
	The new filter then becomes the head of the calling thread's chain,
	which it holds a reference to, and with TSYNC every other thread's
	(section 3.6). All of it from the mode check on happens under the
	team's lock, as Linux's under the siglock.
*/
static int64
set_mode_filter(uint32 flags, uint64 userProgram)
{
	const uint32 knownFlags = LX_SECCOMP_FILTER_FLAG_TSYNC
		| LX_SECCOMP_FILTER_FLAG_LOG | LX_SECCOMP_FILTER_FLAG_SPEC_ALLOW
		| LX_SECCOMP_FILTER_FLAG_NEW_LISTENER
		| LX_SECCOMP_FILTER_FLAG_TSYNC_ESRCH
		| LX_SECCOMP_FILTER_FLAG_WAIT_KILLABLE_RECV;
	if ((flags & ~knownFlags) != 0)
		return -LX_EINVAL;
	// Section 3.2: no listener can be made (NEW_LISTENER, and
	// WAIT_KILLABLE_RECV, which needs one). Linux refuses TSYNC with
	// NEW_LISTENER unless TSYNC_ESRCH is set too, and WAIT_KILLABLE_RECV
	// without NEW_LISTENER, with the same EINVAL. TSYNC_ESRCH alone
	// changes nothing, as on Linux.
	if ((flags & (LX_SECCOMP_FILTER_FLAG_NEW_LISTENER
			| LX_SECCOMP_FILTER_FLAG_WAIT_KILLABLE_RECV)) != 0) {
		return -LX_EINVAL;
	}
	// SPEC_ALLOW: nothing to leave out (Haiku's mitigations are not per
	// thread; section 7); LOG: below.

	linux_sock_fprog program;
	if (renguin_copy_in(&program, userProgram, sizeof(program)) != B_OK)
		return -LX_EFAULT;
	if (program.len == 0 || program.len > BPF_MAXINSNS)
		return -LX_EINVAL;

	// seccomp_prepare_filter(): no_new_privs, or CAP_SYS_ADMIN in the
	// caller's user namespace (Renguin's capability view)
	if (!renguin_current_confinement().no_new_privs
		&& !renguin_capable(LX_CAP_SYS_ADMIN)) {
		return -LX_EACCES;
	}
	if (program.filter == 0)
		return -LX_EINVAL;		// bpf_check_basics_ok()

	const size_t size = program.len * sizeof(linux_sock_filter);
	renguin_seccomp_filter* filter = (renguin_seccomp_filter*)malloc(
		sizeof(renguin_seccomp_filter) + size);
	if (filter == NULL)
		return -LX_ENOMEM;
	MemoryDeleter filterDeleter(filter);
	if (renguin_copy_in(filter->insns, program.filter, size) != B_OK)
		return -LX_EFAULT;

	status_t status = check_classic(filter->insns, program.len);
	if (status == B_OK)
		status = check_seccomp(filter->insns, program.len);
	if (status != B_OK)
		return status == B_NO_MEMORY ? -LX_ENOMEM : -LX_EINVAL;
	const uint32 length = converted_length(filter->insns, program.len);

	renguin_team* teamData;
	renguin_thread* data = thread_data_for_change(&teamData);
	if (data == NULL)
		return -LX_ENOMEM;
	MutexLocker locker(teamData->lock);

	// seccomp_may_assign_mode()
	const uint8 mode = data->confinement.seccomp_mode;
	if (mode != RENGUIN_SECCOMP_MODE_DISABLED
		&& mode != RENGUIN_SECCOMP_MODE_FILTER) {
		return -LX_EINVAL;
	}
	renguin_seccomp_filter* chain = data->confinement.filter;
	if ((mode == RENGUIN_SECCOMP_MODE_DISABLED) != (chain == NULL))
		return -LX_EINVAL;		// a state Renguin cannot represent

	// seccomp_attach_filter(): the converted length of the new program,
	// plus that of each filter on the chain and 4 for each
	const uint32 older = chain != NULL ? chain->path_insns : 0;
	if (length + older > MAX_INSNS_PER_PATH)
		return -LX_ENOMEM;

	// R1c: TSYNC's test, on the caller's chain before the new filter
	if ((flags & LX_SECCOMP_FILTER_FLAG_TSYNC) != 0) {
		const thread_id failed = tsync_check_locked(
			thread_get_current_thread()->team, teamData, data);
		if (failed != 0) {
			if ((flags & LX_SECCOMP_FILTER_FLAG_TSYNC_ESRCH) != 0
				|| failed < 0) {
				return -LX_ESRCH;
			}
			return failed;
		}
	}

	filter->refs = 1;
	filter->prev = chain;
		// the thread's reference to the old head passes to the new one
	filter->count = (chain != NULL ? chain->count : 0) + 1;
	filter->path_insns = length + 4 + older;
	filter->log = (flags & LX_SECCOMP_FILTER_FLAG_LOG) != 0;
	filter->length = program.len;
	filterDeleter.Detach();

	// Section 3.6: the chain is published before the mode, and the entry
	// check reads them in the other order.
	__atomic_store_n(&data->confinement.filter, filter, __ATOMIC_RELEASE);
	__atomic_store_n(&data->confinement.seccomp_mode,
		(uint8)RENGUIN_SECCOMP_MODE_FILTER, __ATOMIC_RELEASE);

	if ((flags & LX_SECCOMP_FILTER_FLAG_TSYNC) != 0)
		tsync_locked(teamData, data);
	return 0;
}


//! seccomp_get_action_avail()
static int64
get_action_avail(uint64 userAction)
{
	uint32 action;
	if (renguin_copy_in(&action, userAction, sizeof(action)) != B_OK)
		return -LX_EFAULT;
	switch (action) {
		case LX_SECCOMP_RET_KILL_PROCESS:
		case LX_SECCOMP_RET_KILL_THREAD:
		case LX_SECCOMP_RET_TRAP:
		case LX_SECCOMP_RET_ERRNO:
		case LX_SECCOMP_RET_TRACE:
		case LX_SECCOMP_RET_LOG:
		case LX_SECCOMP_RET_ALLOW:
			return 0;
		case LX_SECCOMP_RET_USER_NOTIF:
			// no listener can be made (section 3.2)
		default:
			return -LX_EOPNOTSUPP;
	}
}


//! seccomp_get_notif_sizes(): Linux's sizes, though no listener exists
static int64
get_notif_sizes(uint64 userSizes)
{
	linux_seccomp_notif_sizes sizes;
	sizes.seccomp_notif = 16 + sizeof(linux_seccomp_data);
		// id, pid, flags, data
	sizes.seccomp_notif_resp = 24;	// id, val, error, flags
	sizes.seccomp_data = sizeof(linux_seccomp_data);
	if (renguin_copy_out(userSizes, &sizes, sizeof(sizes)) != B_OK)
		return -LX_EFAULT;
	return 0;
}


int64
renguin_seccomp_prctl(int option, uint64 arg2, uint64 arg3, uint64 arg4,
	uint64 arg5)
{
	switch (option) {
		case LX_PR_SET_NO_NEW_PRIVS:
		{
			if (arg2 != 1 || arg3 != 0 || arg4 != 0 || arg5 != 0)
				return -LX_EINVAL;
			renguin_team* teamData;
			renguin_thread* data = thread_data_for_change(&teamData);
			if (data == NULL)
				return -LX_ENOMEM;
			MutexLocker locker(teamData->lock);
			__atomic_store_n(&data->confinement.no_new_privs, true,
				__ATOMIC_RELAXED);
			return 0;
		}
		case LX_PR_GET_NO_NEW_PRIVS:
			if (arg2 != 0 || arg3 != 0 || arg4 != 0 || arg5 != 0)
				return -LX_EINVAL;
			return renguin_current_confinement().no_new_privs ? 1 : 0;

		case LX_PR_GET_SECCOMP:
			return renguin_current_confinement().seccomp_mode;
		case LX_PR_SET_SECCOMP:
			// prctl_set_seccomp(): strict mode ignores the third argument,
			// and prctl has no flags
			if (arg2 == RENGUIN_SECCOMP_MODE_STRICT)
				return set_mode_strict();
			if (arg2 == RENGUIN_SECCOMP_MODE_FILTER)
				return set_mode_filter(0, arg3);
			return -LX_EINVAL;
	}
	return -LX_EINVAL;
}


//! seccomp(unsigned int operation, unsigned int flags, void* args)
int64
renguin_sys_seccomp(uint32 operation, uint32 flags, uint64 args)
{
	switch (operation) {
		case LX_SECCOMP_SET_MODE_STRICT:
			if (flags != 0 || args != 0)
				return -LX_EINVAL;
			return set_mode_strict();
		case LX_SECCOMP_SET_MODE_FILTER:
			return set_mode_filter(flags, args);
		case LX_SECCOMP_GET_ACTION_AVAIL:
			if (flags != 0)
				return -LX_EINVAL;
			return get_action_avail(args);
		case LX_SECCOMP_GET_NOTIF_SIZES:
			if (flags != 0)
				return -LX_EINVAL;
			return get_notif_sizes(args);
	}
	return -LX_EINVAL;
}
