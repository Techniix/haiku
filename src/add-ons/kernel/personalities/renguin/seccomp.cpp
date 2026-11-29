/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * seccomp, part R1a (batch 17): no_new_privs, strict mode and the seccomp()
 * entry. The specification is docs/design/renguin-security-model.md,
 * sections 3.1 and 3.2, with rules 2.1 (fail closed), 2.2 (the check comes
 * first) and 2.5 (inheritance is one-way).
 *
 * Linux counterparts (6.1, the version Renguin reports): kernel/seccomp.c
 * (__secure_computing_strict(), seccomp_set_mode_strict(), do_seccomp(),
 * prctl_set_seccomp(), prctl_get_seccomp()) and kernel/sys.c (prctl's
 * PR_SET_NO_NEW_PRIVS and PR_GET_NO_NEW_PRIVS).
 *
 * Both states are per thread (renguin_thread::confinement). A thread that
 * has no renguin_thread yet (its data is made on demand) has its team's
 * initial_confinement: what the main thread got from the fork()ing or
 * exec'ing thread. Threads made by clone() get their creator's. Nothing
 * clears either state.
 *
 * Filter mode (SECCOMP_SET_MODE_FILTER) is R1b. Until then it fails with
 * EINVAL, as do SECCOMP_GET_ACTION_AVAIL and SECCOMP_GET_NOTIF_SIZES (what
 * a kernel without them answers): libseccomp and Chromium then see a
 * kernel without filters, and nothing is ever reported as enforced that is
 * not (rule 2.1).
 */


#include "renguin.h"
#include "linux_defs.h"

#include <KernelExport.h>
#include <OS.h>

#include <arch/x86/64/iframe.h>
#include <kernel.h>
#include <ksignal.h>
#include <team.h>
#include <thread.h>
#include <util/AutoLock.h>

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

// The calls strict mode allows: Linux's mode1_syscalls for x86-64
// (__NR_seccomp_read, _write, _exit, _sigreturn). exit_group is not one of
// them.
static const int kStrictModeCalls[] = {
	0,		// read
	1,		// write
	60,		// exit
	15,		// rt_sigreturn
};


static renguin_confinement
no_confinement()
{
	renguin_confinement confinement;
	confinement.seccomp_mode = RENGUIN_SECCOMP_MODE_DISABLED;
	confinement.no_new_privs = false;
	return confinement;
}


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


/*!	/proc/<pid>/status and /proc/<pid>/task/<tid>/status ("NoNewPrivs:",
	"Seccomp:"): a thread of the calling team only. Another team's
	per-thread data can go away while it is read (its exec or exit frees
	it without a lock a reader could take), so those lines are left out
	for other teams until R7 brings the ptrace access check that /proc of
	other teams needs anyway (section 6.2).
*/
bool
renguin_thread_confinement(team_id team, thread_id thread,
	renguin_confinement* confinement)
{
	Thread* current = thread_get_current_thread();
	if (current->team->id != team)
		return false;
	renguin_team* teamData = (renguin_team*)current->team->personality_data;
	if (teamData == NULL)
		return false;
	if (thread <= 0) {
		// /proc/<pid>/status is the main thread's, as Linux's is the
		// thread group leader's
		if (current->team->main_thread == NULL)
			return false;
		thread = current->team->main_thread->id;
	}
	if (thread == current->id) {
		*confinement = renguin_current_confinement();
		return true;
	}

	MutexLocker locker(teamData->lock);
	for (renguin_thread* data = teamData->threads; data != NULL;
			data = data->next) {
		if (data->id == thread) {
			*confinement = data->confinement;
			return true;
		}
	}
	// a thread without data of its own yet
	*confinement = teamData->initial_confinement;
	return true;
}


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
	static int32 sLogged = 0;
	if (atomic_add(&sLogged, 1) < 16) {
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


bool
renguin_seccomp_check(Thread* thread, iframe* frame, int number, uint8 mode)
{
	(void)frame;
		// R1b's filters read the registers from it (section 3.4)
	if (mode == RENGUIN_SECCOMP_MODE_STRICT) {
		for (size_t i = 0; i < B_COUNT_OF(kStrictModeCalls); i++) {
			if (number == kStrictModeCalls[i])
				return true;
		}
		seccomp_kill(thread, number, "strict");
		return false;
	}

	// Filter mode cannot be entered before R1b, and any other value is a
	// state Renguin cannot represent: fail closed (rule 2.1). R1b runs
	// the filters here.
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


static int64
set_mode_strict()
{
	renguin_thread* data = renguin_current_thread_data(true);
	if (data == NULL)
		return -LX_ENOMEM;
	// seccomp_may_assign_mode(): no change from one mode to another
	if (data->confinement.seccomp_mode != RENGUIN_SECCOMP_MODE_DISABLED
		&& data->confinement.seccomp_mode != RENGUIN_SECCOMP_MODE_STRICT) {
		return -LX_EINVAL;
	}
	data->confinement.seccomp_mode = RENGUIN_SECCOMP_MODE_STRICT;
	return 0;
}


static int64
set_mode_filter(uint32 flags, uint64 program)
{
	(void)flags;
	(void)program;
	// R1b (sections 3.2 to 3.6). Until then no filter can be installed.
	return -LX_EINVAL;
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
			renguin_thread* data = renguin_current_thread_data(true);
			if (data == NULL)
				return -LX_ENOMEM;
			data->confinement.no_new_privs = true;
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
		case LX_SECCOMP_GET_NOTIF_SIZES:
			// R1b, with the filters they describe
			return -LX_EINVAL;
	}
	return -LX_EINVAL;
}
