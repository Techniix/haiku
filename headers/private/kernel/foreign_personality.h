/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _KERNEL_FOREIGN_PERSONALITY_H
#define _KERNEL_FOREIGN_PERSONALITY_H


/*!	Foreign ABI personalities.

	A personality lets a kernel module run executables of another operating
	system's ABI (for example Linux) directly, without runtime_loader. When a
	team is about to start a new program, the kernel asks every personality
	module whether it claims the executable. The claiming module maps the
	image, builds the initial user stack in its own ABI's format and enters
	userland. From then on, every system call made by a thread of that team
	is passed to the module instead of Haiku's own system call table.

	Native Haiku teams never take any of these paths.

	Personality modules are found under the "personalities" module prefix and
	stay loaded once they have been found.
*/


#include <module.h>
#include <thread_types.h>
#include <debugger.h>


#define FOREIGN_PERSONALITY_MODULE_PREFIX	"personalities"

#define FOREIGN_PERSONALITY_HEADER_SIZE		64
	// bytes of the executable passed to probe(); enough for an ELF64 header


struct iframe;
struct vnode;
struct sigaction;
struct signal_frame_data;


struct foreign_exec_args {
	Team*			team;
	Thread*			thread;			// the team's main thread (the caller)
	const char*		path;			// absolute, normalized path of the
									// executable (symlinks resolved)
	char* const*	flat_args;		// kernel copy: arguments, NULL,
									// environment, NULL, then the strings
	uint32			arg_count;
	uint32			env_count;
	mode_t			umask;
	uint32			flags;			// TEAM_ARGS_FLAG_*
	int				fd;				// executable, opened read-only by the
									// kernel, closed by the kernel
	const uint8*	header;			// first bytes of the executable
	size_t			header_size;

	// set by load()
	addr_t			entry;
	addr_t			stack_pointer;
};


typedef struct foreign_personality_module_info {
	module_info		info;

	const char*		abi_name;
		// short name used in log messages, e.g. "linux"

	status_t		(*probe)(const struct foreign_exec_args* args);
		// Returns B_OK if the personality claims the executable. Must not
		// change any state.

	status_t		(*load)(struct foreign_exec_args* args);
		// Called after a successful probe() from the new team's main thread.
		// The team's old address space contents are already gone. Maps the
		// image, builds the initial user stack and sets entry and
		// stack_pointer.

	status_t		(*enter_userspace)(Thread* thread, addr_t entry,
						addr_t stackPointer);
		// Enters userland with the ABI's initial register state. Does not
		// return on success.

	void			(*syscall)(struct iframe* frame);
		// Handles a system call of a thread of a team using this
		// personality. The call number and arguments are read from the
		// frame and the result is stored in it.

	void			(*team_released)(Team* team);
		// The team stops using this personality: it executes a native
		// program, or it is being deleted. May be NULL.

	status_t		(*team_forked)(Team* parent, Team* child);
		// Called in the parent during fork(), after the child's address
		// space has been copied and before its thread runs. Sets up
		// child->personality_data. May be NULL: the child then starts
		// without personality data.

	void			(*thread_entering_userspace)(Thread* thread, bool forked);
		// Called in a new thread of a team using this personality (for
		// example a fork()ed child's main thread) right before it enters
		// userland for the first time. Haiku's own TLS setup is skipped for
		// such threads. May be NULL.

	status_t		(*setup_signal_frame)(Thread* thread,
						struct sigaction* action,
						struct signal_frame_data* data);
		// Called instead of arch_setup_signal_frame() when a thread of a
		// team using this personality is to run a signal handler: builds the
		// ABI's signal frame on the user stack and points the thread's user
		// iframe at the handler.  data is what Haiku would have put into
		// its own frame (signal info, the mask to restore, the syscall
		// restart flags that were in effect). The handler's block mask is
		// already set. May be NULL: such teams cannot run signal handlers
		// (they have no commpage for Haiku's handler wrapper).

	int				(*native_proc_open)(const char* path, int openMode);
		// Renga: opens a /proc path (already normalized, starting with
		// "/proc/") for a native team, which has no /proc of its own, using
		// the personality's /proc generator. Returns a new file descriptor
		// of the current team, a Haiku error, or B_ENTRY_NOT_FOUND for
		// paths it does not offer to native programs. May be NULL.

	bool			(*native_exec_allowed)(Team* team);
		// Renga (batch 17, R1a): asked, in the team's exec'ing thread, before
		// a team using this personality leaves it for a program no
		// personality claims (a native one), on every such path of
		// foreign_personality_exec(). false: the exec fails with
		// B_NOT_ALLOWED and the native loader is never reached (a confined
		// Linux thread; docs/design/renguin-security-model.md section 6.2).
		// May be NULL: always allowed.
	int				(*open_executable)(Team* team, const char* path);
		// Renga (batch 17, R3a): asked first by foreign_personality_exec()
		// in a team using this personality, for the executable \a path
		// that the team's exec() named. Returns a new kernel descriptor of
		// the file to load (read-only), or B_NOT_SUPPORTED to let the
		// kernel resolve \a path itself. Renguin's mount namespaces
		// resolve the program by vnode before the exec and hand that vnode
		// over here, so the path is never walked again
		// (docs/design/renguin-security-model.md section 4.3). Any other
		// error fails the exec. May be NULL.
	status_t		(*socket_node)(const char* path, bool create, mode_t mode,
						struct vnode** _vnode);
		// Renga (batch 17, R3a): the AF_UNIX path name \a path of a
		// bind() (\a create: a new socket node of \a mode) or connect() by
		// a thread of a team using this personality, as the personality
		// resolves it. B_NOT_SUPPORTED: the kernel's own lookup. On B_OK
		// *_vnode holds a reference for the caller. May be NULL.
	bool			(*signal_delivery)(Thread* thread, const siginfo_t* info,
						const struct sigaction* handler);
		// Renga (batch 17, R7): asked by handle_signals() in a thread of a
		// team using this personality, for every signal it has just
		// dequeued but SIGKILL, SIGKILLTHR and the kernel's own thread
		// signals (cancel, continue), before the signal's action is taken.
		// \a info is the signal (Haiku numbers), \a handler the action the
		// team has for it. No locks are held: the hook may block, for
		// example in a ptrace signal-delivery stop until its tracer
		// resumes it (Linux's ptrace_signal()). false: the signal is
		// discarded (the tracer suppressed it, or the personality queued
		// another one in its place). May be NULL: always delivered.
	bool			(*syscall32)(struct iframe* frame);
		// Renga (batch 18, R13b): an `int $0x80` of a thread of a team
		// using this personality. The kernel has no gate for vector 0x80
		// that user code may use, so the instruction raises a general
		// protection fault naming vector 0x80 (error code 0x402); the
		// fault handler offers it here before it becomes a fault. The
		// personality decides whether it is one of its system calls (the
		// team's ABI and the code segment, never a setting the program can
		// change), advances the instruction pointer past the instruction
		// and handles the call as syscall() does: true. false: the fault
		// is delivered as before. May be NULL: always a fault.
	void			(*thread_exiting)(Thread* thread);
		// Renga (batch 18, R16 PR 3): called by thread_exit() in a thread
		// of a team using this personality, in the thread itself, before
		// anything of it is torn down and while its team's memory is still
		// there: whether it returns, exits, is killed, or dies with its
		// team (a fatal signal, its team's exit). Also called by exec, in
		// the exec'ing thread, before the old program's memory goes (as
		// Linux's exec_mm_release()). For the thread's end-of-life work on
		// user memory, such as Linux's robust futex lists. May be NULL.
} foreign_personality_module_info;


#ifdef __cplusplus
extern "C" {
#endif

status_t	foreign_personality_exec(Team* team, Thread* thread,
				const char* path, char* const* flatArgs, uint32 argCount,
				uint32 envCount, mode_t umask, uint32 flags,
				const foreign_personality_module_info** _personality,
				addr_t* _entry, addr_t* _stackPointer);
	// B_OK: a personality claimed and loaded the executable.
	// B_NOT_SUPPORTED: no personality claimed it; continue natively.
	// B_NOT_ALLOWED: no personality claimed it, and the team's current
	// personality does not allow a native program (native_exec_allowed).
	// Other errors: a personality claimed it but loading failed.

void		foreign_personality_team_released(Team* team);

status_t	foreign_personality_fork(Team* parent, Team* child,
				Thread* childThread);
	// fork(): gives the child the parent's personality, if any

void		foreign_personality_thread_entering_userspace(Thread* thread,
				bool forked);
void		foreign_personality_thread_exiting(Thread* thread);
	// Renga (R16 PR 3): called from thread_exit() and
	// thread_reset_for_exec() (thread_exiting hook)
	// called from enter_userspace() for threads with THREAD_FLAGS_FOREIGN_ABI

void		foreign_personality_syscall(struct iframe* frame);
	// called from the architecture's system call entry

bool		foreign_personality_int80(struct iframe* frame);
	// Renga (batch 18, R13b): called by the general protection fault
	// handler for a user `int $0x80` (error code 0x402) of a thread with
	// THREAD_FLAGS_FOREIGN_ABI, with interrupts enabled; true when the
	// personality handled it as a system call

status_t	foreign_personality_setup_signal_frame(Thread* thread,
				struct sigaction* action, struct signal_frame_data* data);
	// called from setup_signal_frame() (signal.cpp) for threads with
	// THREAD_FLAGS_FOREIGN_ABI

void		foreign_personality_fault_signal(Thread* thread, int number,
				int32 code, int32 error, void* address);
	// Sends the signal for a fault (a bad memory access, an illegal
	// instruction, ...) to a thread with THREAD_FLAGS_FOREIGN_ABI, the way
	// Linux and FreeBSD do: if the signal is blocked or ignored, it is
	// unblocked and its default action restored, so the program ends rather
	// than faulting again forever. It does not call the debugger in; use
	// foreign_personality_fault() from fault paths.

void		foreign_personality_log_user_stack(const char* prefix);
	// Renga: logs the current thread's user instruction pointer and up to 8
	// callers (frame-pointer walk), each as image or mapped file + offset,
	// for diagnosing foreign programs (fault and fatal-signal records).

#define FOREIGN_SI_KERNEL	0x80
	// Renga (R13b): the signal code foreign_personality_fault() gives a
	// fault the kernel itself raised without an address (a general
	// protection fault): Linux's SI_KERNEL; Haiku has no such code, and
	// none of Haiku's codes has this value

void		foreign_personality_fault(Thread* thread, int number, int32 code,
				int32 error, void* address, debug_exception_type exception);
	// Renga: the fault path for threads with THREAD_FLAGS_FOREIGN_ABI
	// (vm_page_fault(), the x86 exception handlers): logs the fault, tells
	// an installed user debugger about it the way native threads' faults
	// are reported (user_debug_exception_occurred(); it may ignore it),
	// then sends the signal with foreign_personality_fault_signal(). With
	// no debugger installed, no debugger is started: the program's own
	// ABI decides (a Linux program dies by the signal, as its parent
	// expects).

bool		foreign_personality_signal_delivery(Thread* thread,
				const siginfo_t* info, const struct sigaction* handler);
	// Renga (batch 17, R7): handle_signals()'s call of the thread's
	// personality's signal_delivery hook (above); true when it has none.

int			foreign_personality_native_proc_open(const char* path,
				int openMode);
	// Renga: /proc for native programs (see native_proc_open above):
	// asks the personality modules that offer it. B_ENTRY_NOT_FOUND if none
	// does or none knows the path.

status_t	foreign_personality_socket_node(const char* path, bool create,
				mode_t mode, struct vnode** _vnode);
	// Renga (batch 17, R3a): for the AF_UNIX protocol, a path name of a
	// bind() or connect() system call of the current thread, resolved by
	// its team's personality (socket_node above). B_NOT_SUPPORTED when it
	// has none or leaves the lookup to the kernel.

status_t	foreign_personality_user_atomic_test_and_set(int32* value,
				int32 newValue, int32 testAgainst, int32* _oldValue);
	// For personalities: compare-and-swap on a 32-bit word of the current
	// team's user memory (futexes). B_BAD_ADDRESS for kernel, misaligned or
	// unmapped addresses. Modules cannot do this themselves, see
	// foreign_personality.cpp.

#ifdef __cplusplus
}
#endif


#endif	/* _KERNEL_FOREIGN_PERSONALITY_H */
