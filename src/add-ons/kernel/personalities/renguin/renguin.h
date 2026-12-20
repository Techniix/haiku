/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _RENGUIN_H
#define _RENGUIN_H


#include <SupportDefs.h>

#include <foreign_personality.h>
#include <lock.h>


// Where the Linux userland lives (the "emul path", FreeBSD's /compat/linux).
// Absolute Linux paths are looked up here first and fall back to Haiku's own
// tree, as FreeBSD's linux_emul_convpath() did. Haiku's "/" is an in-memory
// rootfs, so the tree lives on the boot volume.
#define RENGUIN_LINUX_ROOT	"/boot/system/non-packaged/compat/linux"

// What Linux programs are told about the kernel (uname, /proc).
// FreeBSD reports 5.15 by default (compat.linux.osrelease); glibc refuses
// to start on kernels older than the one it was configured for.
#define RENGUIN_LINUX_RELEASE	"6.1.0-renguin"
#define RENGUIN_LINUX_VERSION	"#1 SMP Renguin on Haiku"
#define RENGUIN_LINUX_HOSTNAME	"haiku"

// Linux ELF constants (ELF64, x86-64).
#define RENGUIN_EI_CLASS		4
#define RENGUIN_EI_DATA			5
#define RENGUIN_EI_OSABI		7
#define RENGUIN_ELFCLASS64		2
#define RENGUIN_ELFDATA2LSB		1
#define RENGUIN_ELFOSABI_SYSV	0
#define RENGUIN_ELFOSABI_LINUX	3
#define RENGUIN_ELFOSABI_GNU	3
#define RENGUIN_ET_EXEC			2
#define RENGUIN_ET_DYN			3
#define RENGUIN_EM_X86_64		62
#define RENGUIN_ELFCLASS32		1	// R13b: i386 programs
#define RENGUIN_EM_386			3
#define RENGUIN_I386_TOP		0xffffe000UL
// i386 ASLR (batch 18): the random part of an i386 team's bases, 8 bits of
// page offset as Linux's mmap_rnd_compat_bits default
#define RENGUIN_I386_RANDOM_PAGES	256
	// R13b: the end of an i386 program's address space; nothing Renguin
	// maps for it reaches above (the top page stays unmapped, as on Linux
	// where TASK_SIZE for a compat task is 0xffffe000)

#define RENGUIN_PT_LOAD			1
#define RENGUIN_PT_DYNAMIC		2
#define RENGUIN_PT_INTERP		3
#define RENGUIN_PT_NOTE			4
#define RENGUIN_PT_PHDR			6
#define RENGUIN_PT_TLS			7
#define RENGUIN_PT_GNU_STACK	0x6474e551

#define RENGUIN_PF_X			0x1
#define RENGUIN_PF_W			0x2
#define RENGUIN_PF_R			0x4

#define RENGUIN_NT_GNU_ABI_TAG	1
#define RENGUIN_GNU_ABI_LINUX	0

// Linux auxiliary vector entry types (a_type).
#define RENGUIN_AT_NULL			0
#define RENGUIN_AT_IGNORE		1
#define RENGUIN_AT_PHDR			3
#define RENGUIN_AT_PHENT		4
#define RENGUIN_AT_PHNUM		5
#define RENGUIN_AT_PAGESZ		6
#define RENGUIN_AT_BASE			7
#define RENGUIN_AT_FLAGS		8
#define RENGUIN_AT_ENTRY		9
#define RENGUIN_AT_UID			11
#define RENGUIN_AT_EUID			12
#define RENGUIN_AT_GID			13
#define RENGUIN_AT_EGID			14
#define RENGUIN_AT_PLATFORM		15
#define RENGUIN_AT_HWCAP		16
#define RENGUIN_AT_CLKTCK		17
#define RENGUIN_AT_SECURE		23
#define RENGUIN_AT_RANDOM		25
#define RENGUIN_AT_HWCAP2		26
#define RENGUIN_AT_EXECFN		31
#define RENGUIN_AT_SYSINFO		32	// R13b PR 5: i386 only (__kernel_vsyscall)
#define RENGUIN_AT_SYSINFO_EHDR	33

#define RENGUIN_AT_RANDOM_LEN	16

// Linux errno values that handlers return directly. The full native->Linux
// table is in abi/linux_errno.h / abi/linux_errno_table.h.
#define RENGUIN_ENOSYS			38


typedef struct {
	uint8	e_ident[16];
	uint16	e_type;
	uint16	e_machine;
	uint32	e_version;
	uint64	e_entry;
	uint64	e_phoff;
	uint64	e_shoff;
	uint32	e_flags;
	uint16	e_ehsize;
	uint16	e_phentsize;
	uint16	e_phnum;
	uint16	e_shentsize;
	uint16	e_shnum;
	uint16	e_shstrndx;
} renguin_ehdr;

typedef struct {
	uint32	p_type;
	uint32	p_flags;
	uint64	p_offset;
	uint64	p_vaddr;
	uint64	p_paddr;
	uint64	p_filesz;
	uint64	p_memsz;
	uint64	p_align;
} renguin_phdr;


#define RENGUIN_BRK_AREA_LOOKUP	(-2)
	// the heap area exists but its ID is not known yet (fork()ed child)


// A Linux signal action as given to rt_sigaction() (the kernel's struct
// sigaction on x86-64).
struct renguin_sigaction {
	uint64	handler;
	uint64	flags;
	uint64	restorer;
	uint64	mask;
};

#define RENGUIN_NSIG	64		// Linux _NSIG


#define RENGUIN_MAX_TIMERS	32		// POSIX timers per process

struct renguin_timer_slot {
	int32		haiku_id;
	int32		thread;
};


// batch 17 (R1a, docs/design/renguin-security-model.md sections 3.1 and
// 3.2): a thread's seccomp mode and no_new_privs flag. Both are per thread,
// as Linux's task_struct::seccomp and PFA_NO_NEW_PRIVS; threads and
// children created later inherit them, exec keeps them, nothing clears
// them (rule 2.5).
#define RENGUIN_SECCOMP_MODE_DISABLED	0	// SECCOMP_MODE_DISABLED
#define RENGUIN_SECCOMP_MODE_STRICT		1	// SECCOMP_MODE_STRICT
#define RENGUIN_SECCOMP_MODE_FILTER		2	// SECCOMP_MODE_FILTER (R1b)

// R1b (section 3.6): a filter chain is an immutable list of
// reference-counted filters, newest first (seccomp.cpp). Every stored
// renguin_confinement (a thread's, a team's initial one, a pending exec's)
// holds one reference to its chain; a copy is stored only through
// renguin_confinement_copy() and given up with renguin_confinement_put().
struct renguin_seccomp_filter;

struct renguin_confinement {
	uint8	seccomp_mode;		// RENGUIN_SECCOMP_MODE_*; written with
								// release ordering after filter, read with
								// acquire ordering (renguin_syscall())
	bool	no_new_privs;		// PR_SET_NO_NEW_PRIVS
	bool	namespaced;			// R2: the team has been in a namespace other
								// than the first (a user namespace today,
								// R3/R4 add the other kinds). Never
								// cleared (rule 2.5), inherited like the
								// rest; TSYNC leaves it alone
	struct renguin_seccomp_filter* filter;
		// R1b: the newest filter of the chain (filter mode), else NULL
};

/*!	Whether a thread with \a confinement may exec only Linux programs
	(section 6.2): a seccomp mode, no_new_privs, or membership of any
	namespace other than the first (R2).
*/
static inline bool
renguin_confined(const renguin_confinement& confinement)
{
	return confinement.seccomp_mode != RENGUIN_SECCOMP_MODE_DISABLED
		|| confinement.no_new_privs || confinement.namespaced;
}


// R2 (docs/design/renguin-security-model.md sections 4.1 and 4.2): a user
// namespace (userns.cpp). Reference-counted; a team's is on userns.cpp's
// membership list, which holds the reference.
struct renguin_userns;
struct renguin_mntns;			// R3a: a mount namespace (mountns.cpp)
struct renguin_pidns;			// R4: a PID namespace (pidns.cpp)
struct renguin_simplens;		// R4 PR B: a UTS, IPC, network or cgroup
								// namespace (simplens.cpp)

// R4 PR B: the kinds simplens.cpp keeps, and the System V object kinds
#define RENGUIN_SIMPLE_NS_KINDS	4
enum {
	RENGUIN_NS_UTS = 0,
	RENGUIN_NS_IPC,
	RENGUIN_NS_NET,
	RENGUIN_NS_CGROUP
};
enum {
	RENGUIN_IPC_SHM = 1,
	RENGUIN_IPC_SEM,
	RENGUIN_IPC_MSG
};
struct renguin_userns_handle;	// userns.cpp: what an open map, setgroups or
								// ns/user file carries (procfs.cpp)
struct file_descriptor;

/*!	R2: what execve() hands the new program besides its root and its
	confinement (path.cpp's record): the capability sets the exec
	recomputes from, and the effective IDs from before the exec, which the
	load puts back when a set-uid or set-gid bit is to be ignored
	(section 4.2). \c valid is false when there was no record.
*/
struct renguin_exec_creds {
	bool	valid;
	uint32	persona;			// R13b: personality(), kept across exec
	uint64	bounding;
	uint64	inheritable;
	uint64	permitted;			// before the exec, for no_new_privs
	uint32	securebits;
	uint32	effective_uid;		// host IDs before the exec
	uint32	effective_gid;
	bool	nosuid;				// R3a: the program is on a nosuid mount
	uint32	mount_flags;		// RENGUIN_MNT_* of the program's mount
								// (/proc/self/exe, security review of R3a)
	int32	oom_score_adj;		// R19: kept across exec, with
	int32	oom_score_adj_min;	// its lower bound for unprivileged writes
};

#define RENGUIN_ALL_CAPABILITIES	((1ULL << 41) - 1)	// CAP_LAST_CAP 40


// Per-team data owned by the personality, hung off Team::personality_data.
struct renguin_team {
	bool	ia32;				// R13b: the program is an i386 image
								// (ELFCLASS32); set at exec from the
								// image, copied at fork, never changed by
								// personality()
	addr_t	stack32_base;		// R13b: its stack area below 4 GiB, or 0
	addr_t	mmap32_base;		// i386 ASLR: where its mmap() looks first
								// (a random page offset from 1 GiB), or 0;
								// R16 PR 4: only when nothing is free
								// below mmap32_top any more
	addr_t	mmap32_top;			// R16 PR 4: an i386 team's unhinted
								// mappings grow down from here (128 MiB
								// below its top, a random page offset
								// lower), or 0
	uint32	persona;			// R13b: personality() (PER_LINUX or
								// PER_LINUX32), inherited at fork and kept
								// at exec
	addr_t	executable_base;	// load bias of the main executable
	addr_t	interpreter_base;	// load bias of the ELF interpreter, or 0
	addr_t	entry;				// executable entry point (biased)
	addr_t	interpreter_entry;	// interpreter entry point (biased), or 0
	addr_t	phdr;				// address of the executable's program headers
	uint16	phentsize;
	uint16	phnum;
	addr_t	brk_start;			// base of the program break (heap)
	addr_t	brk_current;		// current program break (exact, unaligned)
	addr_t	brk_mapped_end;		// end of the pages backing the break
	area_id	brk_area;			// anonymous area backing the heap, or -1;
								// RENGUIN_BRK_AREA_LOOKUP after fork()
	addr_t	fork_clear_child_tid;
		// clone(CLONE_CHILD_CLEARTID) in a fork()ed child: handed to its main
		// thread's renguin_thread when it first runs
	addr_t	fork_set_child_tid;	// clone(CLONE_CHILD_SETTID) in a fork()ed
								// child: written when it first runs
	uint64	fork_unmapped_blocked;
		// the forking thread's blocked signals that have no Haiku number,
		// for the child's main thread
	uint64	fork_gs_base;		// parent's GS base, for a fork()ed child
								// (Haiku's fork copies only the FS base)
	image_id app_image;			// registered B_APP_IMAGE, or -1
	addr_t	vdso_base;			// the vDSO's address (vdso.cpp), or 0
	addr_t	vdso_entry;			// R13b PR 5: an i386 program's
								// __kernel_vsyscall (AT_SYSINFO), or 0
	addr_t*	scratch_free_slots;	// PR #101: slots of the kernel-only window
	int32	scratch_free_count;	// threads gave back (usermem.cpp), and the
	int32	scratch_free_capacity;	// next slot never used; reset in a
	int32	scratch_next_slot;	// fork()ed child; under usermem's lock
	bool	have_linux_root;	// the root (below) existed at exec time
	dev_t	root_device;		// batch 14: the root's directory, for
	ino_t	root_node;			// is_root_dirfd() (path.cpp); set with root
	char	root[B_PATH_NAME_LENGTH];
		// batch 14: the host directory chroot() made this team's "/";
		// "" is RENGUIN_LINUX_ROOT. Inherited on fork(), kept on exec()
		// (path.cpp). Written under the lock below.
	bool	as_user;			// batch 11: uid/gid 0 shown as 1000 (the Renga
								// user as a normal Linux user; switch
								// "linux_user", RENGUIN_ROOT=1 keeps root)
	uint64	capabilities_dropped;	// batch 16: capset() bookkeeping
	uint64	effective_dropped;		// (process.cpp): what was dropped from
									// the permitted and effective sets;
									// inherited on fork(), cleared on exec
									// (R2: but for what the bounding set,
									// SECBIT_NOROOT and no_new_privs keep
									// from coming back)
	uint64	cap_bounding;		// R2: the bounding set (PR_CAPBSET_DROP)
	uint64	cap_inheritable;	// R2: the inheritable set (capset())
	uint32	securebits;			// R2: PR_SET_SECUREBITS
	struct renguin_userns* userns;
		// R2: the team's user namespace, NULL for the first. Borrowed from
		// userns.cpp's membership list (which holds the reference and
		// outlives this data); changed only by the team itself while it is
		// single-threaded (unshare(), setns()), under the lock below
	uint64	ns_permitted;		// R2: the permitted and effective sets in
	uint64	ns_effective;		// a user namespace other than the first,
								// where they are kept as Linux keeps them
								// (process.cpp); the first namespace's
								// stay computed from the effective uid
	bool	secure_exec;		// R2 review: AT_SECURE of the running
								// program (renguin_exec_apply_creds())
	bool	not_dumpable;		// R7: prctl(PR_SET_DUMPABLE, 0), or a
								// set-uid program (secure_exec): only
								// CAP_SYS_PTRACE may trace it
	uint32	umask;				// file creation mask. Haiku's kernel does not
								// apply one (libroot does, in userland), so
								// Renguin applies it for Linux programs
	int32	oom_score_adj;		// R19: /proc/<pid>/oom_score_adj (-1000 to
								// 1000), kept across fork() and exec as on
								// Linux; Haiku has no OOM killer that reads
								// it. Under the team's lock (procfs.cpp).
	int32	oom_score_adj_min;	// R19: the lowest value a team without
								// CAP_SYS_RESOURCE may set (Linux's
								// signal->oom_score_adj_min): 0, or what a
								// privileged write set; kept as the above
	char	exe_path[B_PATH_NAME_LENGTH];
		// host path of the executable (for /proc/self/exe)
	addr_t	arg_start, arg_end;	// argument strings on the initial stack,
	addr_t	env_start, env_end;	// then the environment (/proc/<pid>/cmdline
								// and environ, as Linux's mm->arg_start...)
	int32	trace_match;		// system call trace (syscall.cpp): 0 not yet
								// checked, 1 traced, -1 not traced
	int32	trace_generation;	// the trace setting trace_match is for

	struct renguin_confinement initial_confinement;
		// batch 17 (R1a): the confinement of a thread of this team that has
		// no renguin_thread yet (its data is made on demand): the main
		// thread after fork() (the forking thread's) or exec (the exec'ing
		// thread's). Set before the team's first thread runs; after that
		// only TSYNC (R1c) changes it, under the lock below, to a chain it
		// is an ancestor of. A thread's own data starts from it.

	struct renguin_pidns* pidns;
		// R4: the team's PID namespace and the one its children are made in
	struct renguin_pidns* pidns_children;
		// (Linux's pid_ns_for_children), NULL for the first. Borrowed from
		// pidns.cpp's membership list (which holds the references, like
		// userns above); changed only by the team itself (unshare(),
		// setns()), under the lock below, or by the fork hook
	struct renguin_simplens* simplens[RENGUIN_SIMPLE_NS_KINDS];
		// R4 PR B: the team's UTS, IPC, network and cgroup namespaces (NULL:
		// the first), borrowed from simplens.cpp's membership list, changed
		// as pidns above
	int32	ns_pid;				// R4: the team's number in its own PID
								// namespace (its host ID in the first)
	struct renguin_fs_share* fs_share;
		// R6: the clone(CLONE_FS) share of the root, working directory and
		// umask (fsshare.cpp), with a reference; NULL: none. Set by the
		// team itself (under the lock below) or by the fork hook
	int32	fs_share_seen;		// the share's generation last taken over
	struct renguin_mntns* mntns;
		// R3a: the team's mount namespace, NULL for the first table.
		// Borrowed from mountns.cpp's membership list (which holds the
		// reference, like userns above); changed only by the team itself
		// while single-threaded (unshare(), setns()), under the lock below
	struct vnode* exe_vnode;	// R3a: the executable, with a reference
								// (Linux's mm->exe_file), for
								// /proc/self/exe inside a namespace
	uint32	exe_mount_flags;	// RENGUIN_MNT_* of the mount it was
								// executed from
	dev_t	start_device;		// R3a: mountns.cpp's cache of the mount a
	ino_t	start_node;			// relative lookup starts in (the working
	int32	start_mount;		// directory's): its node, the mount ID and
	int32	start_generation;	// the table generation it is valid for

	mutex	lock;				// guards threads, the program break (brk_*),
								// sigactions, and (R1c) every write of a
								// confinement of the team and the copies
								// that keep one (seccomp.cpp)
	struct renguin_thread* threads;
		// per-thread data of this team's threads (threads.cpp); freed with
		// the team, whichever way its threads ended

	struct renguin_timer_slot timers[RENGUIN_MAX_TIMERS];
		// POSIX timers (timers.cpp) by Linux timer ID: Haiku's timer ID
		// (0 free, -1 being made) and its thread (-1: a team timer)

	struct renguin_sigaction sigactions[RENGUIN_NSIG + 1];
		// what each rt_sigaction() asked for, by Linux signal number. Haiku
		// holds the actions themselves (for signals it has a number for);
		// this adds SA_RESTORER and the Linux flags and mask.
};


struct renguin_fork_request;

// Per-thread data owned by the personality, hung off Thread::personality_data
// and listed in renguin_team::threads. Created on demand; only the owning
// thread changes it once that thread runs.
struct renguin_thread {
	struct renguin_thread* next;	// in renguin_team::threads
	thread_id	id;
	addr_t		clear_child_tid;	// set_tid_address()/CLONE_CHILD_CLEARTID:
									// zeroed and futex-woken on thread exit
	addr_t		robust_list;		// set_robust_list() head, or 0
	bool		robust_list32;		// R16: an i386 head (12 bytes, 32-bit
									// pointers), set by i386 call 311
	struct renguin_fork_request* fork_request;
		// what clone() asked of _user_fork(), for renguin_team_forked()
	bool		starting;			// created by clone(CLONE_THREAD), has not
									// entered userland yet
	bool		altstack_autodisarm;	// sigaltstack(SS_AUTODISARM)
	uint8		restart_policy;		// RENGUIN_RESTART_*: how the current system
									// call may be restarted after a signal
	bool		forced_sigsegv;		// force_sigsegv() sent the thread to
	addr_t		forced_sigsegv_ip;	// address 0; where it really was
	uint64		unmapped_blocked;	// blocked Linux signals that have no Haiku
									// number (Haiku keeps the rest)
	int8		nice;				// setpriority() value (sysinfo.cpp), when
	bool		nice_set;			// nice_set
	area_id		scratch_area;		// PR C: the thread's scratch area
	team_id		scratch_team;		// (usermem.cpp), its team, and its
	addr_t		scratch_base;		// base; 0: none yet
	bool		i386_call;			// R13b PR 3: the current (or last) call
									// came through int $0x80 of an i386
									// program (syscall.cpp)
	bool		compat_nested_ok;	// R13b PR 3: this call's converted i386
									// structures (ia32.cpp) may point into
									// the scratch they lie in
	uint32		compat_scratch_used;	// R13b PR 3: bytes at the top of the
									// scratch area holding them, for this
									// call (usermem.cpp)
	struct renguin_confinement confinement;
		// batch 17 (R1a): this thread's seccomp mode and no_new_privs; R1b:
		// its filter chain. Changed by the thread itself and by another
		// thread's TSYNC (R1c), always under renguin_team::lock; read by
		// the system call entry without a lock.
};


#ifdef __cplusplus
extern "C" {
#endif

// errno.cpp
int		renguin_errno_from_haiku(status_t status);

// ptrace.cpp (batch 17, R7)
#define RENGUIN_PTRACE_MODE_READ		0x01	// Linux's PTRACE_MODE_*
#define RENGUIN_PTRACE_MODE_ATTACH		0x02
#define RENGUIN_PTRACE_MODE_FSCREDS		0x04
#define RENGUIN_PTRACE_MODE_REALCREDS	0x08
int64	renguin_ptrace_may_access(team_id target, uint32 mode);
	// the one check of who may trace or read whom: 0 or a Linux errno
int64	renguin_sys_ptrace(int64 request, int64 pid, uint64 addr, uint64 data);
int64	renguin_sys_process_vm(int64 pid, uint64 localVectors,
			uint64 localCount, uint64 remoteVectors, uint64 remoteCount,
			uint64 flags, bool write);
bool	renguin_ptrace_signal_delivery(Thread* thread, const siginfo_t* info,
			const struct sigaction* handler);
bool	renguin_ptrace_syscall_entry(struct iframe* frame);
void	renguin_ptrace_syscall_exit(struct iframe* frame);
bool	renguin_ptrace_seccomp_stop(struct iframe* frame, uint32 data);
void	renguin_ptrace_exit_event(int exitCode);
void	renguin_ptrace_new_child(thread_id child, team_id childTeam,
			uint64 cloneFlags, bool thread);
void	renguin_ptrace_thread_starting(Thread* thread);
void	renguin_ptrace_exec(Team* team, Thread* thread);
bool	renguin_ptrace_team_traced(team_id team);
void	renguin_ptrace_thread_exit(Thread* thread, int exitCode);
void	renguin_ptrace_team_gone(Team* team, bool dying,
			bool neverStarted);
void	renguin_ptrace_fork_flags(uint64 flags);
int		renguin_seccomp_may_trace(Team* target);
	// seccomp.cpp: the filter rule of the one check (security model 5.1)
int64	renguin_ptrace_set_ptracer(int64 ptracer);
void	renguin_ptrace_init();
mutex*	renguin_exec_cred_lock(team_id team);
	// PR #103 review: an exec's credentials against ATTACH and TRACEME
int		renguin_seccomp_team_may_trace(Team* tracer, Team* target);
	// seccomp.cpp: the filter rule for a whole tracer team (TRACEME's
	// parent); 1 yes, 0 no, -1 try again (the data locks are only tried)
void	renguin_ptrace_settings(bool restricted);
bool	renguin_ptrace_restricted();
bool	renguin_ptrace_is_tracer();
int64	renguin_ptrace_wait(int64 pid, bool consume, int32* _status,
			bool* _ended);
int64	renguin_ptrace_mem_open(team_id team, uint64 linuxFlags);

// Encode a Haiku result for return in rax: a byte count or value stays,
// a negative Haiku status_t becomes a negative Linux errno.
static inline int64
renguin_encode(ssize_t result)
{
	if (result < 0)
		return -(int64)renguin_errno_from_haiku((status_t)result);
	return result;
}

// loader.cpp
status_t	renguin_probe(const struct foreign_exec_args* args);
bool		renguin_is_linux_image(int fd, const uint8* header,
				size_t headerSize, Team* team);
	// batch 17 (R1a): probe_executable() on an open file
status_t	renguin_load(struct foreign_exec_args* args);
status_t	renguin_enter_userspace(Thread* thread, addr_t entry,
				addr_t stackPointer);
void		renguin_team_released(Team* team);
void		renguin_trace_team_released(renguin_team* data);
bool		renguin_is_linux_team(Team* team);

// exec.cpp
status_t	renguin_team_forked(Team* parent, Team* child);
int64		renguin_sys_clone(uint64 flags, uint64 newStack, uint64 parentTid,
				uint64 childTid, uint64 tls);
int64		renguin_clone(uint64 flags, uint64 newStack, uint64 parentTid,
				uint64 childTid, uint64 tls, bool clone3, uint64 pidfdAddress);
int64		renguin_clone_namespace_check(uint64 flags, bool clone3);
	// R2: clone() and clone3() with their namespace flags
int64		renguin_sys_fork();
int64		renguin_sys_vfork();
int64		renguin_sys_wait4(int64 pid, uint64 status, uint64 options,
				uint64 rusage);
int64		renguin_sys_waitid(int idType, int64 id, uint64 info,
				uint64 options, uint64 rusage);
int64		renguin_sys_close_range(uint32 first, uint32 last,
				uint64 flags);
int64		renguin_sys_execve(uint64 path, uint64 argv, uint64 envp,
				bool pointers32 = false);
int64		renguin_execve_common(const char* kernelPath, uint64 userPath,
				uint64 argv, uint64 envp, bool pointers32, bool noFollow);
int64		renguin_sys_execveat(int64 dirFD, uint64 path, uint64 argv,
				uint64 envp, uint64 flags, bool pointers32 = false);
	// R19 (exec.cpp)
status_t	renguin_fd_dir_linux_path(int fd, char* path, size_t size);
	// R19 (procfs.cpp): the Linux path of a directory descriptor
	// R13b PR 3: with \a pointers32, argv and envp are i386 arrays

// threads.cpp
status_t	renguin_team_threads_init(struct renguin_team* data);
bool		renguin_team_single_threaded_locked(Team* team,
				struct renguin_team* data);
	// R2: no thread but the caller, none being made; the caller holds
	// data->lock
void		renguin_team_threads_free(struct renguin_team* data);
void		renguin_thread_entering_userspace(Thread* thread, bool forked);
struct renguin_thread* renguin_current_thread_data(bool create);
	// the calling thread's data; with create, allocated if missing (NULL if
	// out of memory)
bool		renguin_is_thread_clone(uint64 flags);
	// clone() flags asking for a thread (shared memory) rather than a process
int64		renguin_clone_thread(uint64 flags, uint64 newStack,
				uint64 parentTid, uint64 childTid, uint64 tls);
void		renguin_thread_exit(status_t status);
	// the calling thread ends on its way back to userland
int64		renguin_sys_set_tid_address(uint64 tidptr);
int64		renguin_sys_set_robust_list(uint64 head, uint64 length);
void		renguin_thread_exiting(Thread* thread);
	// R16 PR 3: the thread_exiting hook; the dying thread's robust list
int64		renguin_sys_get_robust_list(int64 tid, uint64 head, uint64 length);
int64		renguin_sys_clone3(uint64 args, uint64 size);
int64		renguin_sys_sched_getaffinity(int64 pid, uint64 size, uint64 mask);
int64		renguin_sys_sched_setaffinity(int64 pid, uint64 size, uint64 mask);
int64		renguin_sys_getcpu(uint64 cpu, uint64 node, uint64 cache);
int64		renguin_sys_membarrier(int64 command, uint32 flags, int64 cpu);
void		renguin_reload_trace_settings();

// futex.cpp
status_t	renguin_futex_init();
void		renguin_futex_uninit();
int64		renguin_sys_futex(uint64 address, uint64 op, uint64 value,
				uint64 timeout, uint64 address2, uint64 value3);
int32		renguin_futex_wake(team_id team, addr_t address, int32 count);
	// wakes up to count waiters on a futex word of the given team
int64		renguin_sys_futex_waitv(uint64 waiters, uint64 count, uint64 flags,
				uint64 timeout, uint64 clock);
				// R16 PR 2

// signal.cpp
enum {
	RENGUIN_RESTART_SYS = 0,
		// Linux's ERESTARTSYS: restart if no handler runs, or the handler has
		// SA_RESTART (Haiku's own rule)
	RENGUIN_RESTART_NOHAND
		// ERESTARTNOHAND/ERESTART_RESTARTBLOCK: restart only if no handler
		// runs; a handler means EINTR (nanosleep, sigtimedwait)
};
void		renguin_set_restart(int policy, const bigtime_t* deadline);
void		renguin_cancel_restart();
	// a call returning partial progress after an interruption
	// the current call was interrupted and may be restarted; a deadline is
	// kept for the restarted call (renguin_restarted_deadline())
bool		renguin_restarted_deadline(bigtime_t* _deadline);
	// true, with the saved deadline, if this call is a restart
int			renguin_native_proc_open(const char* path, int openMode);
	// Renga: /proc for native programs (foreign_personality.h)
status_t	renguin_setup_signal_frame(Thread* thread, struct sigaction* action,
				struct signal_frame_data* data);
void		renguin_reset_fpu_state(Thread* thread);
sigset_t	renguin_push_signal_mask(uint64 linuxMask);
void		renguin_pop_signal_mask(sigset_t oldMask, bool interrupted);
	// a temporary signal mask for the wait of ppoll/pselect6
	// the initial FPU state, loaded on the way to userland
int64		renguin_sys_rt_sigaction(uint64 signal, uint64 action,
				uint64 oldAction, uint64 sigsetSize);
int64		renguin_sys_rt_sigprocmask(uint64 how, uint64 set, uint64 oldSet,
				uint64 sigsetSize);
int64		renguin_sys_rt_sigreturn();
int64		renguin_sys_sigaltstack(uint64 stack, uint64 oldStack);
int64		renguin_sys_rt_sigpending(uint64 set, uint64 sigsetSize);
int64		renguin_sys_rt_sigsuspend(uint64 mask, uint64 sigsetSize);
int64		renguin_sys_pause();
int64		renguin_sys_rt_sigtimedwait(uint64 set, uint64 info, uint64 timeout,
				uint64 sigsetSize);
int64		renguin_sys_rt_sigqueueinfo(int64 pid, uint64 signal, uint64 info);
int64		renguin_sys_rt_tgsigqueueinfo(int64 tgid, int64 tid, uint64 signal,
				uint64 info);
int64		renguin_sys_setitimer(uint64 which, uint64 newValue,
				uint64 oldValue);
int64		renguin_sys_getitimer(uint64 which, uint64 value);
int64		renguin_sys_alarm(uint64 seconds);

// timers.cpp
int64		renguin_sys_timer_create(uint64 clockId, uint64 event,
				uint64 timerId);
int64		renguin_sys_timer_settime(uint64 timerId, uint64 flags,
				uint64 newValue, uint64 oldValue);
int64		renguin_sys_timer_gettime(uint64 timerId, uint64 value);
int64		renguin_sys_timer_getoverrun(uint64 timerId);
int64		renguin_sys_timer_delete(uint64 timerId);
void		renguin_timers_init(struct renguin_team* data);

// xattr.cpp: how a call names its file: a path (following a final link or
// not) or an open descriptor
enum xattr_target {
	XATTR_PATH,
	XATTR_LINK,
	XATTR_FD
};
void		renguin_xattr_settings(bool enabled);
int64		renguin_sys_getxattr(enum xattr_target target, uint64 file,
				uint64 name, uint64 value, uint64 size);
int64		renguin_sys_setxattr(enum xattr_target target, uint64 file,
				uint64 name, uint64 value, uint64 size, uint64 flags);
int64		renguin_sys_removexattr(enum xattr_target target, uint64 file,
				uint64 name);
int64		renguin_sys_listxattr(enum xattr_target target, uint64 file,
				uint64 list, uint64 size);

// vdso.cpp
addr_t		renguin_map_vdso(Team* team);
addr_t		renguin_map_vdso32(Team* team, addr_t* _entry);
				// R13b PR 5: the i386 vDSO below 4 GiB, and in \a _entry its
				// __kernel_vsyscall; 0 when there is none
addr_t		renguin_vdso32_sigreturn(const renguin_team* data, bool rt);
				// R13b PR 5: the i386 vDSO's __kernel_(rt_)sigreturn in the
				// team's vDSO, or 0

// ipc.cpp
int64		renguin_sys_shmget(uint64 key, uint64 size, uint64 flags);
int64		renguin_sys_shmat(uint64 id, uint64 address, uint64 flags);
int64		renguin_sys_shmdt(uint64 address);
int64		renguin_sys_shmctl(uint64 id, uint64 command, uint64 buffer);
int64		renguin_sys_semget(uint64 key, uint64 count, uint64 flags);
int64		renguin_sys_semtimedop(uint64 id, uint64 operations, uint64 count,
				uint64 timeout);
int64		renguin_sys_semctl(uint64 id, uint64 number, uint64 command,
				uint64 argument);
int64		renguin_sys_msgget(uint64 key, uint64 flags);
int64		renguin_sys_msgsnd(uint64 id, uint64 message, uint64 size,
				uint64 flags);
int64		renguin_sys_msgrcv(uint64 id, uint64 message, uint64 size,
				uint64 type, uint64 flags);
int64		renguin_sys_msgctl(uint64 id, uint64 command, uint64 buffer);

// seccomp.cpp (batch 17, R1a; docs/design/renguin-security-model.md
// section 3): no_new_privs, strict mode and the seccomp() entry
struct renguin_confinement renguin_current_confinement();
	// the calling thread's
void		renguin_current_confinement_copy(
				struct renguin_confinement* to);
	// R1c: a consistent copy with a chain reference, read under the
	// team's lock (TSYNC may change the calling thread's confinement)
bool		renguin_thread_confinement(team_id team, thread_id thread,
				struct renguin_confinement* confinement,
				uint32* filterCount);
	// a thread of the calling team (thread <= 0: its main thread), for
	// /proc; false for other teams. The returned confinement's filter is
	// NULL (the chain may go away once the lock is dropped); filterCount
	// is the chain's length
void		renguin_confinement_copy(struct renguin_confinement* to,
				const struct renguin_confinement* from);
	// stores a copy of \a from in \a to, which holds no chain, with a
	// reference to the chain
void		renguin_confinement_put(struct renguin_confinement* confinement);
	// gives up \a confinement's chain reference (NULL afterwards)
bool		renguin_seccomp_check(Thread* thread, struct iframe* frame,
				int number, uint8 mode);
	// the seccomp check of the system call entry (rule 2.2) for a thread
	// in a seccomp mode: false if the call must not run; rax then holds
	// what the thread sees (the errno, or the call number for TRAP), or
	// the thread is being killed
int64		renguin_seccomp_prctl(int option, uint64 arg2, uint64 arg3,
				uint64 arg4, uint64 arg5);
	// PR_SET/GET_NO_NEW_PRIVS, PR_SET/GET_SECCOMP
int64		renguin_sys_seccomp(uint32 operation, uint32 flags, uint64 args);
bool		renguin_native_exec_allowed(Team* team);
	// foreign_personality_module_info::native_exec_allowed
void		renguin_exec_refused(Team* team, const char* why);
	// a confined exec refused past its point of no return: the team ends
	// as by SIGSEGV
#define RENGUIN_SECCOMP_MODE_DEAD	0xff
#define RENGUIN_SI_SECCOMP			0x5ecc
	// R1b: the Haiku si_code of a SIGSYS from a seccomp TRAP; its siginfo
	// becomes Linux's SYS_SECCOMP one (signal.cpp): si_errno the data,
	// si_addr the call address, si_status the number, si_value the arch
	// the entry check's value for a Linux thread without team data: the
	// thread is killed (fail closed)

// userns.cpp (R2, security model sections 4.1 and 4.2): user namespaces,
// the ID maps and the views of IDs through them
void		renguin_userns_init();
void		renguin_userns_put(struct renguin_userns* ns);
struct renguin_userns* renguin_userns_acquire(struct renguin_userns* ns);
struct renguin_userns* renguin_userns_parent(const struct renguin_userns* ns);
	// security review of R3a: mountns.cpp charges every level
struct renguin_userns* renguin_team_userns(team_id team);
	// the team's namespace with a reference (NULL: the first)
struct renguin_userns* renguin_userns_member(team_id team);
	// the same, borrowed: for the team's own data (renguin_load())
status_t	renguin_userns_forked(team_id child, struct renguin_userns* ns);
	// fork(): the child joins \a ns (NULL: the first); B_NO_MEMORY
void		renguin_userns_team_gone(team_id team);
	// the team died or left the personality (a native exec)
status_t	renguin_userns_create_for_clone(struct renguin_userns** _ns);
	// clone(CLONE_NEWUSER): a new namespace for the child, created with
	// the caller's credentials (Linux's create_user_ns() checks)
void		renguin_userns_enter_new(struct renguin_team* child, Team* team);
	// fork hook: the clone()d child's data takes its new namespace's
	// capabilities and confinement flag
uint32		renguin_userns_level(const struct renguin_team* data);
uint32		renguin_uid_view(const struct renguin_team* data, uint32 hostID);
uint32		renguin_kernel_id_view(const struct renguin_team* data, bool gid);
				// fix/udev-chromium-root: the kernel's own credentials
				// (Linux's GLOBAL_ROOT_UID/GID) as \a data sees them
uint32		renguin_gid_view(const struct renguin_team* data, uint32 hostID);
	// a host ID as the team sees it: the overflow ID 65534 when unmapped
bool		renguin_uid_host(const struct renguin_team* data, uint32 linuxID,
				uint32* _hostID);
bool		renguin_gid_host(const struct renguin_team* data, uint32 linuxID,
				uint32* _hostID);
	// and back: false when the ID is not mapped (EINVAL for the callers)
bool		renguin_userns_capable(int capability, struct renguin_userns* ns);
	// Linux's ns_capable(ns, capability) for the calling team; ns NULL is
	// its own namespace
bool		renguin_userns_setgroups_allowed();
	// setgroups() inside the calling team's namespace (may_setgroups())
int64		renguin_sys_unshare(uint64 flags);
int64		renguin_sys_setns(int fd, int type);
int32		renguin_userns_max_namespaces();
int64		renguin_userns_max_open(uint64 flags, const struct stat* fileStat,
				const char* procPath);
	// R5: /proc/sys/user/max_user_namespaces
int64		renguin_userns_proc_open(team_id pid, const char* name,
				uint64 flags, const struct stat* st, const char* procPath);
	// /proc/<pid>/uid_map, gid_map, setgroups (name; \a st and \a procPath
	// are what fstat() and readlink() of the descriptor say), and ns/user
	// ("ns"; both NULL)
bool		renguin_userns_proc_stat(team_id pid, const char* kind,
				struct stat* st);
	// what stat() of /proc/<pid>/ns/user, followed, reports
int64		renguin_userns_ns_link(team_id pid, const char* kind, char* target,
				size_t size);
	// R3a: \a kind "user" or "mnt"
int64		renguin_userns_handle_write(struct renguin_userns_handle* handle,
				uint64 buffer, size_t count, off_t position);
	// write() of a map or setgroups file at the open file's \a position
	// (procfs.cpp's write hook, under its lock): the count or -errno
void		renguin_userns_handle_free(struct renguin_userns_handle* handle);
	// the descriptor holding \a handle is freed
void		renguin_exec_apply_creds(Team* team, struct renguin_team* data,
				const struct renguin_exec_creds* creds, int fd);
	// renguin_load(): set-uid and set-gid bits ignored or honoured
	// (section 4.2), and the capabilities recomputed (section 4.2)
bool		renguin_may_read_team(team_id pid);
	// the interim ptrace read check of /proc/<pid>/ns/user (section 6.2; R7
	// brings the whole ptrace_may_access())

// mountns.cpp (R3a, security model section 4.3): mount namespaces, the
// mount table per namespace, and the walk that resolves every path inside
// one by vnode
#define RENGUIN_NS_FOLLOW		0x0001	// follow a final symbolic link
#define RENGUIN_NS_CREATE		0x0002	// the last component may be missing
#define RENGUIN_NS_PARENT		0x0004	// the last component is not resolved
										// (looked up without following, for
										// unlink, rename, mkdir...)
#define RENGUIN_NS_EMPTY		0x0008	// an empty path is the start itself
#define RENGUIN_NS_NO_PROC		0x0010	// a /proc result is ENOENT
#define RENGUIN_NS_PATH			0x0020	// compute the result's path
#define RENGUIN_NS_MOUNTPOINT	0x0040	// R3b: onto the newest mount on the
										// result, also for "." and a start
#define RENGUIN_NS_NO_XDEV		0x0100	// openat2() RESOLVE_NO_XDEV
#define RENGUIN_NS_NO_MAGICLINKS 0x0200	// RESOLVE_NO_MAGICLINKS
#define RENGUIN_NS_NO_SYMLINKS	0x0400	// RESOLVE_NO_SYMLINKS
#define RENGUIN_NS_BENEATH		0x0800	// RESOLVE_BENEATH
#define RENGUIN_NS_IN_ROOT		0x1000	// RESOLVE_IN_ROOT

// a mount's flags (mountns.cpp), as Linux's MNT_* ones
#define RENGUIN_MNT_RDONLY		0x0001
#define RENGUIN_MNT_NOSUID		0x0002
#define RENGUIN_MNT_NODEV		0x0004
#define RENGUIN_MNT_NOEXEC		0x0008
// R3b, in a walk's result only: a devpts or mqueue mount, whose names
// cannot be made, removed or changed (EPERM; RENGUIN_MNT_RDONLY is set with
// it, so that every write route refuses); and whether the flags are known
// (a descriptor or working directory with no record of its mount came from
// the first table: its flags are the first table's, section 4.3)
#define RENGUIN_MNT_NOCREATE	0x0010
#define RENGUIN_MNT_KNOWN		0x8000

/*!	R3a: what renguin_ns_lookup() found. \c vnode is the object (NULL when
	the last component is missing, with RENGUIN_NS_CREATE or
	RENGUIN_NS_PARENT); \c dir and \c name the directory and entry name of
	the last component (\c dir NULL when the path ends at a mount root, at
	"/", or in "." or ".."). References are given up by
	renguin_ns_path_put().
*/
struct renguin_ns_path {
	struct vnode*	vnode;
	struct vnode*	dir;
	char			name[B_FILE_NAME_LENGTH];
	uint32			flags;			// RENGUIN_MNT_* of the mount of vnode
	uint32			dir_flags;		// ... of dir (a new entry's mount)
	int32			mount_id;		// the mount of vnode, -1: none known
	int32			dir_mount_id;
	bool			mount_root;		// vnode is the root of a mount
	bool			leaf_mounted;	// RENGUIN_NS_PARENT: the entry is a mount
									// point in this namespace
	bool			leaf_special;	// RENGUIN_NS_PARENT: "/", "." or ".."
	bool			in_proc;		// a /proc file: proc_path names it
	struct renguin_fs_instance* devpts;	// R3b: the devpts instance whose
									// ptmx vnode is (a reference)
	struct renguin_fs_instance* pty_of;	// step 2c: the devpts instance a
									// pty's name was looked up in (a
									// reference; not for its ptmx)
	char			proc_path[96];	// RENGUIN_PROC_PATH_MAX
	char*			path;			// RENGUIN_NS_PATH: the namespace path
};

#define RENGUIN_FD_MNT_RDONLY	0x01000000
#define RENGUIN_FD_MNT_NOEXEC	0x02000000
#define RENGUIN_FD_MNT_NOSUID	0x04000000
#define RENGUIN_FD_MNT_NODEV	0x00800000
#define RENGUIN_FD_MNT_KNOWN	0x10000000
	// R3b: the descriptor was opened through a namespace's walk, so the
	// bits above are its mount's (otherwise it came from the first table)
	// R3a: kept in a descriptor's open_mode by renguin_ns_open(): the
	// flags of the mount the file was opened through, so that they follow
	// the open file description (dup, fork, SCM_RIGHTS) as Linux's
	// f_path.mnt does. Haiku keeps open_mode's other bits as they are.
#define RENGUIN_FD_MNT_MASK		(RENGUIN_FD_MNT_RDONLY | RENGUIN_FD_MNT_NOEXEC \
	| RENGUIN_FD_MNT_NOSUID | RENGUIN_FD_MNT_NODEV | RENGUIN_FD_MNT_KNOWN)

void		renguin_mntns_init();
bool		renguin_ns_active();
	// the calling team is in a mount table other than the first
status_t	renguin_ns_lookup(int dirfd, const char* path, uint32 flags,
				struct renguin_ns_path* result);
	// the walk of section 4.3 (rule 2.4) for the calling team, of a
	// kernel copy of a Linux path; with no namespace, the first table's view
	// (openat2() there)
status_t	renguin_ns_user_lookup(int dirfd, uint64 userPath, uint32 flags,
				struct renguin_ns_path* result);
	// the same for a path in user memory
void		renguin_ns_path_put(struct renguin_ns_path* result);
int			renguin_ns_dir_fd(const struct renguin_ns_path* result);
	// a kernel descriptor of result->dir (close it with _kern_close())
int			renguin_ns_node_fd(struct vnode* vnode);
	// a kernel descriptor of a file or directory (read-only)
uint32		renguin_fd_mount_flags(int fd, bool kernel = false);
int			renguin_pin_fd(int fd);
	// PR #108 review, third round: a kernel descriptor of the calling
	// team's \a fd's open file description, from one lookup of the number
	// (a sibling thread can give it to another description at any time):
	// read its marks and act on it, never on the number again; close it
	// with _kern_close()
int			renguin_install_kernel_fd_marked(int kernelFD, bool closeOnExec,
				uint32 mountFlags, bool record, const char* path,
				int32 mountID);
	// PR #108 review: marks put on the descriptor before it is published
	// keeps RENGUIN_MNT_* in the descriptor (RENGUIN_FD_MNT_*)
	// RENGUIN_MNT_* of the mount a descriptor of the calling team was
	// opened through (0: none known)
int64		renguin_ns_open(int dirfd, uint64 path, uint64 flags, uint64 mode,
				uint32 resolve);
	// open() inside a namespace (and openat2())
int64		renguin_sys_openat2(int dirfd, uint64 path, uint64 how,
				uint64 size);
int64		renguin_sys_mount(uint64 source, uint64 target, uint64 type,
				uint64 flags, uint64 data);
int64		renguin_sys_umount2(uint64 target, uint64 flags);
int64		renguin_sys_open_by_handle_at(int mountfd, uint64 handle,
				uint64 flags);
int64		renguin_sys_name_to_handle_at(int dirfd, uint64 path,
				uint64 handle, uint64 mountID, uint64 flags);
int64		renguin_mntns_unshare(bool newUserNamespace);
	// unshare(CLONE_NEWNS), after any CLONE_NEWUSER of the same call
status_t	renguin_mntns_create_for_clone(struct renguin_userns* owner,
				struct renguin_mntns** _ns);
	// clone(CLONE_NEWNS): a copy of the caller's table, owned by \a owner
	// (the child's user namespace)
void		renguin_mntns_put(struct renguin_mntns* ns);
struct renguin_mntns* renguin_mntns_acquire(struct renguin_mntns* ns);
status_t	renguin_mntns_forked(team_id child, struct renguin_mntns* ns);
void		renguin_mntns_team_gone(team_id team);
struct renguin_mntns* renguin_mntns_member(team_id team);
	// borrowed, for the team's own data (renguin_load())
void		renguin_mntns_entered(struct renguin_team* data);
	// the team's data takes its namespace's root (and the I/O context root,
	// defence in depth)
struct renguin_mntns* renguin_mntns_acquire_of(team_id team);
	// /proc/<pid>/ns/mnt: the team's namespace, with a reference; NULL for
	// the first table
uint32		renguin_mntns_inode(const struct renguin_mntns* ns);
struct renguin_userns* renguin_mntns_owner(const struct renguin_mntns* ns);
status_t	renguin_mntns_join(struct renguin_mntns* ns);
	// setns() into \a ns, checked by the caller: the team's root and
	// working directory become its root
bool		renguin_mntns_generate(team_id pid, char* buffer, size_t size,
				size_t* _used, bool mountinfo);
	// /proc/<pid>/mounts and mountinfo of a team in a namespace other than
	// the first (false: in the first table)
bool		renguin_ns_mount_flags_of(int fd, uint64* _statfsFlags);
	// statfs() f_flags of a descriptor's mount
status_t	renguin_ns_root_vnode(struct vnode** _vnode);
	// the namespace's root, with a reference

// pidns.cpp (R4, security model sections 4.4 and 4.5): PID namespaces, the
// pid translation, and process descriptors for Linux programs
void		renguin_pidns_init();
void		renguin_pidns_put(struct renguin_pidns* ns);
struct renguin_pidns* renguin_pidns_acquire(struct renguin_pidns* ns);
bool		renguin_pidns_active();
	// the calling team is in a PID namespace other than the first
int32		renguin_pid_view(int32 hostID);
	// a host team or thread ID as the calling team's namespace numbers it;
	// 0 if it has no number there (identity in the first)
int32		renguin_pid_host(int32 localID);
	// a number of the calling team's namespace as a host ID; -1 if there is
	// none (identity in the first)
int32		renguin_self_tid(Thread* thread);
	// a thread's ID in its own team's namespace (gettid(), futex words)
int32		renguin_pid_parent_view();
	// getppid()
int64		renguin_pidns_create_for_clone(struct renguin_userns* owner,
				struct renguin_pidns** _ns);
int64		renguin_pidns_unshare();
/*!	R4 review, finding 11: what renguin_pidns_fork_check() sets aside for a
	fork, so that the fork hook cannot fail: a number at every level and the
	child's membership entry.
*/
struct renguin_pid_reservation {
	struct renguin_pidns*	ns;		// with a reference; NULL: the first
	struct pid_entry*		entries[33];	// the namespace's level first
	int32					levels;
	bool					is_init;
	struct pidns_member*	member;
	struct team_record*		records[2];	// review fix round 2: spares for
										// the child's and parent's records
};
void		renguin_pidns_forked(Team* parent, Team* child,
				struct renguin_team* childData,
				struct renguin_pid_reservation* reservation);
	// takes what renguin_pidns_fork_check() set aside; never fails
void		renguin_pidns_release(struct renguin_pid_reservation* reservation);
status_t	renguin_pidns_thread_created(team_id team, thread_id thread);
	// review fix round 2: a new thread's numbers; B_WOULD_BLOCK when a
	// level is full
bool		renguin_pidns_children_own();
int64		renguin_signal_target_check(team_id target, int linuxSignal);
	// R4 review: 0 send, 1 drop quietly (pid 1), or a negative errno
	// (a confined team signalling a native one: EPERM)
int64		renguin_pidns_fork_check(struct renguin_pidns* newNS,
				struct renguin_pid_reservation* reservation);
	// before a fork: ENOMEM into a namespace whose pid 1 has exited
void		renguin_pidns_child_started(team_id child);
void		renguin_pidns_team_gone(team_id team, bool dying,
				bool neverStarted);
void		renguin_pidns_thread_gone(team_id team, thread_id thread);
void		renguin_pidns_reaped(team_id team);
void		renguin_pidns_entered(struct renguin_team* data, team_id team);
bool		renguin_pidns_init_ignores(team_id target, int linuxSignal);
int64		renguin_pidns_kill_many(int32 pid, int haikuSignal,
				int linuxSignal);
	// kill(0), kill(-1) and kill(-pgrp) inside a namespace
struct renguin_pidns* renguin_pidns_acquire_of(team_id team,
				bool forChildren, bool* _missing);
	// /proc/<pid>/ns/pid or pid_for_children, with a reference (NULL: the
	// first); \a _missing: pid_for_children whose pid 1 does not exist yet
	// (ENOENT)
uint32		renguin_pidns_inode(const struct renguin_pidns* ns);
struct renguin_userns* renguin_pidns_owner(const struct renguin_pidns* ns);
int64		renguin_pidns_join(struct renguin_pidns* target);
bool		renguin_pidns_list(void (*callback)(int32 host, int32 local,
				void* cookie), void* cookie);
// simplens.cpp (R4 PR B, security model section 4.4): UTS, IPC, network
// and cgroup namespaces
struct renguin_simplens* renguin_simplens_acquire(
				struct renguin_simplens* ns);
void		renguin_simplens_put(struct renguin_simplens* ns);
void		renguin_simplens_put_all(struct renguin_simplens** namespaces);
void		renguin_simplens_entered(struct renguin_team* data, team_id team);
void		renguin_simplens_team_gone(team_id team);
status_t	renguin_simplens_forked(team_id child,
				struct renguin_team* childData,
				struct renguin_team* parentData,
				struct renguin_simplens* const* fresh);
int64		renguin_simplens_create_for_clone(uint64 flags,
				struct renguin_userns* owner,
				struct renguin_simplens** fresh);
	// \a fresh: RENGUIN_SIMPLE_NS_KINDS entries
int64		renguin_simplens_install(struct renguin_simplens* const* fresh);
int64		renguin_simplens_join(int32 kind, struct renguin_simplens* target);
int32		renguin_simplens_kind(const char* name);
const char*	renguin_simplens_kind_name(int32 kind);
struct renguin_simplens* renguin_simplens_acquire_of(team_id team,
				int32 kind);
uint32		renguin_simplens_inode(int32 kind,
				const struct renguin_simplens* ns);
struct renguin_userns* renguin_simplens_owner(
				const struct renguin_simplens* ns);
void		renguin_uts_names(char* hostname, size_t hostSize,
				char* domainname, size_t domainSize);
int64		renguin_sys_set_uts_name(uint64 name, int64 length, bool domain);
int64		renguin_ipcns_get(int32 kind, int32 key, int flags,
				int (*create)(key_t key, int flags, void* cookie),
				void* cookie,
				int64 (*fits)(int32 id, int flags, void* cookie));
	// fits: an existing object's size and permission check (0, or a
	// negative errno), review fix round 2
bool		renguin_ipcns_check(int32 kind, int32 id, int32* _key);
void		renguin_ipcns_removed(int32 kind, int32 id);
void		renguin_ipcns_uninit();
	// module UNINIT: waits for the IPC namespace teardown threads
bool		renguin_netns_active();
uint32		renguin_netns_inode();

int64		renguin_sys_pidfd_open(int64 pid, uint64 flags);
int64		renguin_sys_pidfd_send_signal(int fd, int64 signal, uint64 info,
				uint64 flags);
int64		renguin_sys_pidfd_getfd(int pidfd, int targetFD, uint64 flags);
int64		renguin_pidfd_wait_target(int fd, team_id* _team,
				bool* _nonBlocking);
int64		renguin_pidfd_for_child(team_id child);
status_t	renguin_ns_proc_object(const char* procPath, struct vnode** _vnode,
				uint32* _mountFlags);
	// security review of R3a: inside a namespace, the object of
	// /proc/<pid>/exe, cwd or root (renguin_proc_link_vnode(): the calling
	// team's own only) and the flags of its mount; never a host path
status_t	renguin_ns_cwd_vnode(struct vnode** _vnode, uint32* _mountFlags);
	// the working directory, with the flags of the mount it was entered
	// through (0 when not known)
status_t	renguin_ns_set_cwd(int fd, uint32 mountFlags,
				bool kernel = false);
	// chdir() and fchdir(): the working directory becomes \a fd's
	// directory (_user_setcwd()), with \a mountFlags recorded beside it
int64		renguin_ns_getcwd(char* buffer, size_t size);
	// getcwd() inside a namespace: the length with the NUL, or -errno
bool		renguin_ns_fd_path(int fd, char* buffer, size_t size,
				bool kernel = false);
int32		renguin_ns_fd_mount(int fd, bool kernel = false);
	// the mount (-1: none) and namespace path (O_PATH) the namespace's
	// open() of \a fd recorded
int			renguin_proc_fd_of(const char* procPath);
void		renguin_netns_ports_purge(uint32 namespaceInode);
bool		renguin_proc_fd_generated(const char* procPath, char* generated,
				size_t size);
status_t	renguin_ns_proc_path(const char* procPath, char* buffer,
				size_t size);
status_t	renguin_ns_vnode_path(struct vnode* vnode, char* buffer,
				size_t size);
	// the namespace path of a directory (or "(unreachable)...")
status_t	renguin_ns_exec_resolve(const char* path, struct vnode** _vnode,
				uint32* _mountFlags, char* nsPath = NULL,
				size_t nsPathSize = 0);
	// \a nsPath (optional): the program's absolute namespace path
status_t	renguin_ns_exec_resolve_in(struct renguin_mntns* ns,
				const char* path, struct vnode** _vnode, uint32* _mountFlags,
				char* nsPath = NULL, size_t nsPathSize = 0);
	// the same in \a ns, for renguin_load() (the team's data is not in
	// place yet)
	// execve() inside a namespace: the program's vnode
int			renguin_open_executable(Team* team, const char* path);
status_t	renguin_socket_node(const char* path, bool create, mode_t mode,
				struct vnode** _vnode);
	// foreign_personality_module_info hooks
int			renguin_install_kernel_fd(int kernelFD, bool closeOnExec);
	// moves a kernel descriptor into the calling team's table
int64		renguin_sys_pivot_root(uint64 newRoot, uint64 putOld);
	// R3b: pivot_root() inside a mount namespace
int64		renguin_ns_chroot(uint64 userPath);
int64		renguin_ns_chroot_empty();
	// R6: chroot() to a /proc directory: an empty root (mountns.cpp)
void		renguin_mntns_fs_snapshot(struct renguin_mntns** _ns,
				struct vnode** _root, int32* _rootMount, uint32* _cwdFlags);
status_t	renguin_mntns_fs_adopt(struct renguin_mntns* ns, struct vnode* root,
				int32 rootMount, struct vnode* cwd, uint32 cwdFlags);
	// R6: clone(CLONE_FS) (fsshare.cpp)
struct renguin_fs_share;
status_t	renguin_fs_share_prepare();
void		renguin_fs_share_forked(struct renguin_team* parent,
				struct renguin_team* child, bool cloneFS);
void		renguin_fs_share_leave(struct renguin_team* data);
void		renguin_fs_share_put(struct renguin_fs_share* share);
void		renguin_fs_share_changed();
status_t	renguin_fs_share_apply(struct renguin_team* data);
bool		renguin_fs_share_shared(struct renguin_team* data);
	// R3b: chroot() inside a mount namespace (the team's root position)
bool		renguin_ns_chrooted();
	// R3b: Linux's current_chrooted() inside a namespace
int64		renguin_ns_rofs_error(uint32 flags);
	// R3b: -EPERM for RENGUIN_MNT_NOCREATE, -EROFS otherwise

// mountfs.cpp (R3b): the file systems a mount namespace mounts
#define RENGUIN_FS_TMPFS		1
#define RENGUIN_FS_DEVPTS		2
#define RENGUIN_FS_MQUEUE		3
struct renguin_fs_instance;
status_t	renguin_fs_mount_tmpfs(const char* path, mode_t mode,
				dev_t* _device);
	// R6: /dev/shm (path.cpp)
bool		renguin_dev_shm_sticky_denied(int dirfd, uint64 hostPath);
bool		renguin_dev_shm_sticky_denied_vnode(struct vnode* vnode);
	// R6: the sticky bit of /dev/shm for unlink and rename (path.cpp)
void		renguin_fs_instances_init();
void		renguin_fs_instances_uninit();
status_t	renguin_fs_instance_new(int32 kind, off_t size, mode_t mode,
				struct renguin_fs_instance** _instance);
	// a new volume no path reaches; \a size and \a mode for tmpfs (0: the
	// defaults)
struct renguin_fs_instance* renguin_fs_instance_acquire(
				struct renguin_fs_instance* instance);
void		renguin_fs_instance_put(struct renguin_fs_instance* instance);
	// the last reference unmounts the volume (later, while it is busy)
struct vnode* renguin_fs_instance_root(struct renguin_fs_instance* instance);
int32		renguin_fs_instance_kind(struct renguin_fs_instance* instance);
int32		renguin_fs_kind_of_device(dev_t device);
	// RENGUIN_FS_* of a live instance's volume, -1 for any other
int64		renguin_fs_parse_options(int32 kind, const char* data,
				off_t* _size, mode_t* _mode);
	// Linux's options of a new mount: 0 or -EINVAL
status_t	renguin_devpts_lookup(struct renguin_fs_instance* instance,
				const char* name, struct vnode** _vnode, bool* _isPtmx);
	// "ptmx" or a pty number of the instance: Haiku's device vnode
int64		renguin_devpts_register(struct renguin_fs_instance* instance,
				int fd, bool kernel);
	// the master \a fd, just opened through the instance's ptmx: its number
bool		renguin_devpts_holds(struct renguin_fs_instance* instance, int fd);
	// step 2c: the pty open as kernel \a fd is still a live one of it
bool		renguin_devpts_number(int32 haikuIndex, uint32* _number);
	// TIOCGPTN: the number a devpts instance gave Haiku's pty
status_t	renguin_tty_index(int fd, int32* _index);
status_t	renguin_tty_index_kernel(int kernelFD, int32* _index);
	// tty.cpp: Haiku's pty index of a pty descriptor

// syscall.cpp
void		renguin_syscall(struct iframe* frame);
struct renguin_team* renguin_current_team();

// batch 14: chroot() (path.cpp). The current team's root as a host path
// (RENGUIN_LINUX_ROOT unless it called chroot()); exec keeps a team's
// root across the new program's load.
const char*	renguin_root_prefix();
// batch 17 (R1a): the record also carries the exec'ing thread's
// confinement to the new program, and refuses a native program for a
// confined thread (section 6.2): renguin_exec_claim() claims such an image
// for Renguin and renguin_exec_take() then says B_NOT_ALLOWED, so the
// kernel never starts it natively.
status_t	renguin_exec_keep(team_id team, const char* root,
				const struct renguin_confinement* confinement,
				const struct renguin_exec_creds* creds = NULL,
				struct vnode* program = NULL);
	// R3a: \a program (a reference the record takes over on success) is
	// the file the new program is loaded from, inside a namespace
	// (renguin_open_executable())
struct vnode* renguin_exec_program(team_id team);
	// R3a: the recorded program, with a reference, or NULL
status_t	renguin_exec_take(team_id team, char* root, size_t size,
				struct renguin_confinement* confinement,
				struct renguin_exec_creds* creds);
	// B_OK, B_ENTRY_NOT_FOUND (no record: root and confinement unchanged),
	// or B_NOT_ALLOWED (a confined thread's exec of a native program)
status_t	renguin_exec_refresh(team_id team,
				const struct renguin_confinement* confinement);
	// R1c: renguin_probe() of the team's own exec, once its other threads
	// are gone: the record gets the exec'ing thread's confinement as it is
	// now (another thread's TSYNC may have changed it after execve() made
	// the record); a record is made for a confined thread that has none
bool		renguin_exec_claim(team_id team, bool linuxImage);
	// renguin_probe(): whether Renguin claims the image (a Linux one, or
	// any image the team's confined exec must not start natively)
bool		renguin_exec_release_root(team_id team, bool dying);
	// true when the team keeps its record for a Linux program's load (R2:
	// its namespace membership stays then)
int32		renguin_exec_root_count();
int64		renguin_sys_chroot(uint64 path);
bool		renguin_creates_shadow(int dirfd, uint64 userPath);
	// batch 14: whether creating userPath (as Haiku resolves it from dirfd)
	// makes a top-level entry of the Linux root that hides Haiku's own
status_t	renguin_resolve_in_root_of(const char* root,
				const char* linuxPath, uint32 flags, char* hostPath,
				size_t hostPathSize);

// usermem.cpp: checked copies to and from the Linux program's memory. Unlike
// a bare user_memcpy(), these refuse kernel addresses. They return B_OK or
// B_BAD_ADDRESS.
status_t	renguin_copy_in(void* to, uint64 userFrom, size_t size);
status_t	renguin_copy_out(uint64 userTo, const void* from, size_t size);
ssize_t		renguin_copy_string_in(char* to, uint64 userFrom, size_t size);
	// returns the length, B_NAME_TOO_LONG, or B_BAD_ADDRESS
status_t	renguin_user_atomic_cmpxchg(uint64 address, uint32 expected,
				uint32 newValue, uint32* _oldValue);
	// atomic compare-and-swap of an aligned user word; *_oldValue is what
	// was there (the swap happened if it equals expected)

// usermem.cpp: scratch space in the calling thread's user stack, below the
// System V red zone, for passing data to Haiku's _user_* calls (which only
// accept user addresses). Valid until the syscall returns.
struct renguin_scratch {
	addr_t	next;
	addr_t	limit;		// lowest usable address; 0: not looked up yet
};
void		renguin_scratch_init(struct renguin_scratch* scratch);
uint64		renguin_scratch_alloc(struct renguin_scratch* scratch, size_t size);
uint64		renguin_scratch_put(struct renguin_scratch* scratch,
				const void* data, size_t size);
	// returns 0 if there is no scratch space
void		renguin_scratch_free(struct renguin_team* teamData,
				struct renguin_thread* data, bool reuse);
void		renguin_scratch_forked(Team* child, struct renguin_team* childData);
void		renguin_scratch_team_free(struct renguin_team* teamData);
bool		renguin_in_scratch_window(uint64 address, uint64 size);
uint64		renguin_scratch_window_poison(void);
bool		renguin_scratch_window_ensure(void);
	// fix/scratch-window-hardening: the team's kernel-only window
extern const char* const kRenguinScratchName;

// path.cpp: Linux root ("emul path") handling.
#define RENGUIN_STATUS_IN_PROC	(B_GENERAL_ERROR_BASE + 0x5250)
	// a path that leads into /proc (through the Linux root's own /proc, or a
	// link into it such as /etc/mtab): the path returned is the Linux
	// /proc path, for procfs.cpp. renguin_encode() makes it EACCES for the
	// calls that don't take /proc paths.
#define RENGUIN_PATH_FOLLOW_LEAF	0x1		// resolve a final symlink
#define RENGUIN_PATH_MAY_CREATE		0x2		// final component may not exist
status_t	renguin_resolve_in_root(const char* linuxPath, uint32 flags,
				char* hostPath, size_t hostPathSize);
	// B_OK if the path exists under the Linux root; hostPath is then the
	// fully resolved host path. B_ENTRY_NOT_FOUND otherwise.
status_t	renguin_get_user_path(uint64 userPath, uint32 flags, char* path,
				size_t pathSize, int dirfd = -100 /* LX_AT_FDCWD */);
	// copies a path from userland and translates absolute paths into the
	// Linux root where they exist there; a relative path with a \a dirfd
	// that is the team's "/" is taken as absolute (batch 14)
void		renguin_hardlink_settings(bool copy);
void		renguin_user_settings(bool asUser);
bool		renguin_user_default();
uint32		renguin_linux_id(uint32 hostID);
	// process.cpp, batch 11: a user as the Linux program sees it; R2:
	// through its user namespace's uid_map (renguin_uid_view())
uint32		renguin_linux_gid(uint32 hostID);
	// R2: a group, through the gid_map
bool		renguin_host_uid(uint32 linuxID, uint32* _hostID);
bool		renguin_host_gid(uint32 linuxID, uint32* _hostID);
	// and back, for chown() and setuid() & co.; R2: false for an ID the
	// namespace does not map (the callers return EINVAL)
	// fsops.cpp, batch 11: hard links as copies on BFS (switch)
uint64		renguin_user_path(struct renguin_scratch* scratch, uint64 userPath,
				uint32 flags, status_t* _status,
				int dirfd = -100 /* LX_AT_FDCWD */);
	// like renguin_get_user_path(), but returns a user-space copy of the
	// translated path for Haiku's _user_* calls (or userPath unchanged)
status_t	renguin_translate_path(char* path, size_t pathSize, uint32 flags);
	// the translation renguin_get_user_path() applies, for a path already
	// in the kernel (an AF_UNIX socket address)
void		renguin_host_to_linux_path(char* path);
// Renga: Haiku's pty nodes under their Linux names (devpts): the slave
// /dev/tt/<l><h> is /dev/pts/<n>, the master /dev/pt/<l><h> is /dev/ptmx.
int			open_flags_to_haiku(uint64 flags);
void		renguin_host_to_linux_device(char* path, size_t size);
// GPU nodes (drm.cpp, GPU item step 2)
enum {
	RENGUIN_GPU_NONE = 0,
	RENGUIN_GPU_DRI,		// /dev/dri/renderD<N>
	RENGUIN_GPU_NVIDIA		// nvidiactl, nvidia-modeset, nvidia<N>
};
uint32		renguin_linux_rdev(const struct stat& st);
int			renguin_gpu_fd_kind(int fd);
int			renguin_gpu_device_kind(const char* name);
	// RENGUIN_GPU_* of a devfs name ("dri/renderD128")
// The device allowlist of confined sandboxes (devices.cpp, step 2c)
enum {
	RENGUIN_DEVICE_NEVER	= 0,
	RENGUIN_DEVICE_ALWAYS	= 0x01,
	RENGUIN_DEVICE_GAMEPAD	= 0x02,		// the Manager's switches
	RENGUIN_DEVICE_SOUND	= 0x04,
	RENGUIN_DEVICE_DRI		= 0x08,
	RENGUIN_DEVICE_VIDEO	= 0x10,
	RENGUIN_DEVICE_TERMINAL	= 0x20		// Haiku's pt/ and tt/
};
uint32		renguin_device_class(const char* name);
void		renguin_device_settings(uint32 enabledClasses);
bool		renguin_device_open_allowed(const struct stat& st, bool laterTable,
				bool viaDevpts);
	// may a confined team open the node \a st describes: in a later table
	// the allowlist, in the first table all but the never-allowed class
bool		renguin_gpu_linux_path_to_host(char* path, size_t size);
struct renguin_drm_node {
	uint32	minor;				// 128 + N
	bool	pci;				// else shown under devices/virtual
	char	slot[16];			// "0000:01:00.0"
	uint16	vendor;
	uint16	device;
	uint16	subsystem_vendor;
	uint16	subsystem_device;
	uint8	revision;
	uint32	class_code;			// base << 16 | sub << 8 | interface
};
int32		renguin_drm_nodes(renguin_drm_node* nodes, int32 maxCount);
bool		renguin_drm_find_node(uint32 minor, renguin_drm_node* _node);
void		renguin_drm_node_parent(const renguin_drm_node& node, char* path,
				size_t size);

bool		renguin_linux_pts_to_host(const char* path, char* hostPath,
				size_t size);
	// strips the Linux root prefix from a host path, in place

// net.cpp: sockets on Haiku's network stack, read-only NETLINK_ROUTE
int64		renguin_sys_socket(int64 family, uint64 type, int64 protocol);
int64		renguin_sys_socketpair(int64 family, uint64 type, int64 protocol,
				uint64 fds);
int64		renguin_sys_bind(int fd, uint64 address, uint64 length);
int64		renguin_sys_connect(int fd, uint64 address, uint64 length);
int64		renguin_sys_listen(int fd, int64 backlog);
int64		renguin_sys_accept4(int fd, uint64 address, uint64 length,
				uint64 flags);
int64		renguin_sys_getsockname(int fd, uint64 address, uint64 length);
int64		renguin_sys_getpeername(int fd, uint64 address, uint64 length);
int64		renguin_sys_shutdown(int fd, int64 how);
int64		renguin_sys_sendto(int fd, uint64 buffer, uint64 length,
				uint64 flags, uint64 address, uint64 addressLength);
int64		renguin_sys_recvfrom(int fd, uint64 buffer, uint64 length,
				uint64 flags, uint64 address, uint64 addressLength);
int64		renguin_sys_sendmsg(int fd, uint64 message, uint64 flags);
int64		renguin_sys_recvmsg(int fd, uint64 message, uint64 flags);
int64		renguin_sys_sendmmsg(int fd, uint64 vector, uint64 count,
				uint64 flags);
int64		renguin_sys_recvmmsg(int fd, uint64 vector, uint64 count,
				uint64 flags, uint64 timeout);
int64		renguin_sys_setsockopt(int fd, int64 level, int64 option,
				uint64 value, uint64 length);
int64		renguin_sys_getsockopt(int fd, int64 level, int64 option,
				uint64 value, uint64 length);
int64		renguin_net_ioctl(int fd, uint32 command, uint64 arg,
				bool* _handled);
int64		renguin_netlink_write(int fd, uint64 buffer, uint64 length,
				bool vector, bool* _handled);

// fds.cpp: epoll, eventfd, timerfd, signalfd, inotify, memfd on Renga's own
int64		renguin_sys_epoll_create(int64 size);
int64		renguin_sys_epoll_create1(uint64 flags);
int64		renguin_sys_epoll_ctl(int epfd, int64 op, int fd, uint64 event);
int64		renguin_sys_epoll_pwait(int epfd, uint64 events, int64 maxEvents,
				int64 timeoutMs, uint64 mask, uint64 maskSize);
int64		renguin_sys_epoll_pwait2(int epfd, uint64 events, int64 maxEvents,
				uint64 timeout, uint64 mask, uint64 maskSize);
int64		renguin_sys_eventfd2(uint64 initialValue, uint64 flags);
int64		renguin_sys_timerfd_create(int64 clock, uint64 flags);
int64		renguin_sys_timerfd_settime(int fd, uint64 flags, uint64 newValue,
				uint64 oldValue);
int64		renguin_sys_timerfd_gettime(int fd, uint64 value);
int64		renguin_sys_signalfd4(int fd, uint64 mask, uint64 maskSize,
				uint64 flags);
bool		renguin_is_signalfd(int fd);
int64		renguin_signalfd_read(int fd, uint64 buffer, uint64 count);
int64		renguin_sys_inotify_init1(uint64 flags);
int64		renguin_sys_inotify_add_watch(int fd, uint64 path, uint64 mask);
int64		renguin_sys_inotify_rm_watch(int fd, int64 watch);
int64		renguin_sys_memfd_create(uint64 name, uint64 flags);
int64		renguin_fcntl_seals(int fd, bool add, uint64 seals);

// mem.cpp
int64		renguin_sys_brk(uint64 addr);
int64		renguin_sys_mmap(uint64 addr, uint64 length, uint64 prot,
				uint64 flags, int64 fd, int64 offset);
int64		renguin_sys_munmap(uint64 addr, uint64 length);
addr_t		renguin_find_free_topdown(team_id team, addr_t top, addr_t floor,
				size_t size);
	// R16 PR 4: the highest free range below top (i386 mmap(), the i386
	// interpreter), or 0
int64		renguin_sys_mprotect(uint64 addr, uint64 length, uint64 prot);

// coverage.cpp (R19)
#define LINUX_CLOCK_REALTIME_ID	0
int64		renguin_sys_adjtimex(int32 clock, uint64 userTimex);
int64		renguin_sys_ioprio(int32 which, int32 who, int32 ioprio);

// R19: getdents() (file.cpp), sched_getattr()/sched_setattr() (sysinfo.cpp)
int64		renguin_sys_getdents(int fd, uint64 buffer, uint64 count);
int64		renguin_sys_sched_getattr(int64 pid, uint64 attr, uint64 size,
				uint64 flags);
int64		renguin_sys_sched_setattr(int64 pid, uint64 attr, uint64 flags);

// R19 (fsops.cpp): splice, tee, vmsplice
int64		renguin_sys_splice(int inFD, uint64 inOffset, int outFD,
				uint64 outOffset, uint64 length, uint32 flags);
int64		renguin_sys_tee(int inFD, int outFD, uint64 length, uint32 flags);
int64		renguin_sys_vmsplice(int fd, uint64 iov, uint64 count,
				uint32 flags);

// mqueue.cpp (R19)
int64		renguin_sys_mq_open(uint64 name, uint64 flags, uint64 mode,
				uint64 attr);
int64		renguin_sys_mq_unlink(uint64 name);
int64		renguin_sys_mq_timedsend(uint64 fd, uint64 buffer, uint64 length,
				uint64 priority, uint64 timeout);
int64		renguin_sys_mq_timedreceive(uint64 fd, uint64 buffer,
				uint64 length, uint64 priority, uint64 timeout);
int64		renguin_sys_mq_notify(uint64 fd, uint64 event);
int64		renguin_sys_mq_getsetattr(uint64 fd, uint64 newAttr,
				uint64 oldAttr);
int64		renguin_sys_mremap(uint64 oldAddr, uint64 oldSize, uint64 newSize,
				uint64 flags, uint64 newAddr);
int64		renguin_sys_msync(uint64 addr, uint64 length, uint64 flags);
int64		renguin_sys_madvise(uint64 addr, uint64 length, uint64 advice);
int64		renguin_sys_mincore(uint64 addr, uint64 length, uint64 vector);

// file.cpp
uint32		renguin_current_umask();
int64		renguin_sys_read(int fd, uint64 buffer, uint64 count);
int64		renguin_sys_write(int fd, uint64 buffer, uint64 count);
int64		renguin_sys_pread64(int fd, uint64 buffer, uint64 count,
				int64 offset);
int64		renguin_sys_pwrite64(int fd, uint64 buffer, uint64 count,
				int64 offset);
int64		renguin_sys_writev(int fd, uint64 iov, uint64 count);
int64		renguin_sys_readv(int fd, uint64 iov, uint64 count);
int64		renguin_sys_preadv(int fd, uint64 iov, uint64 count,
				int64 position, uint64 flags, bool write, bool variant2);
int64		renguin_sys_openat(int dirfd, uint64 path, uint64 flags, uint64 mode);
int64		renguin_sys_close(int fd);
int64		renguin_sys_lseek(int fd, int64 offset, int whence);
int64		renguin_sys_fstat(int fd, uint64 statbuf);
int64		renguin_sys_newfstatat(int dirfd, uint64 path, uint64 statbuf,
				uint64 flags);
int64		renguin_sys_readlinkat(int dirfd, uint64 path, uint64 buffer,
				uint64 size);
int64		renguin_sys_faccessat(int dirfd, uint64 path, uint64 mode,
				uint64 flags);
int64		renguin_sys_getdents64(int fd, uint64 buffer, uint64 count);
int64		renguin_sys_dup(int fd);
int64		renguin_sys_dup3(int oldfd, int newfd, uint64 flags, bool isDup2);
int64		renguin_sys_pipe2(uint64 fds, uint64 flags);
int64		renguin_sys_fcntl(int fd, uint64 cmd, uint64 arg);
int64		renguin_sys_getcwd(uint64 buffer, uint64 size);
int64		renguin_sys_chdir(uint64 path);
int64		renguin_sys_fchdir(int fd);
int64		renguin_sys_mkdirat(int dirfd, uint64 path, uint64 mode);
int64		renguin_sys_unlinkat(int dirfd, uint64 path, uint64 flags);
int64		renguin_sys_renameat(int olddirfd, uint64 oldpath, int newdirfd,
				uint64 newpath);
int64		renguin_sys_fsync(int fd);
int64		renguin_sys_ftruncate(int fd, int64 length);

void		renguin_linux_atime(const struct stat& st, struct timespec* atime);
	// the access time shown to Linux programs (mtime on BFS, see file.cpp)
int64		renguin_stat_at(int dirfd, uint64 path, uint64 flags,
				struct stat* st, int32* _mountID = NULL);
	// stat() for newfstatat and statx; 0 or a negative Linux errno

// procfs.cpp: the Linux /proc. Paths are checked raw, before translation.
#define RENGUIN_PROC_PATH_MAX	96
void		renguin_procfs_init();
void		renguin_proc_init_team(struct renguin_team* data);
bool		renguin_proc_path(int dirfd, const char* rawPath, char* procPath,
				size_t procPathSize);
	// true if rawPath (relative to dirfd) names something under /proc;
	// procPath is then the normalized absolute path
int64		renguin_proc_stat(const char* procPath, bool followLeaf,
				struct stat* st);
int64		renguin_proc_readlink(const char* procPath, char* target,
				size_t size);
	// the target's length, or a negative Linux errno
int64		renguin_proc_open(const char* procPath, uint64 linuxFlags);
int64		renguin_proc_access(const char* procPath, int mode,
				bool followLeaf = true);
int64		renguin_proc_content_fd(const char* content, size_t size,
				uint64 access, bool closeOnExec, const struct stat* st,
				const char* link, const char* reopen,
				struct renguin_userns_handle* handle);
	// R2: a new descriptor of an open /proc file holding \a content, with
	// \a handle (owned by the descriptor on success), Linux access mode
	// \a access, fstat() \a st, readlink() \a link and the /proc path
	// that reopening it opens (NULL: it is duplicated)
bool		renguin_proc_is_file_fd(int fd);
	// an open /proc file of the calling team (fstatfs(): procfs)
struct renguin_userns_handle* renguin_proc_userns_handle(int fd,
				struct file_descriptor** _descriptor);
	// the handle of the calling team's descriptor \a fd, NULL for any
	// other; the caller then puts *_descriptor (put_fd())
bool		renguin_proc_getdents(int fd, uint64 buffer, uint64 count,
				int64* _result);
bool		renguin_proc_lseek(int fd, int64 offset, int whence,
				int64* _result);
	// false: fd is not a /proc directory
bool		renguin_proc_fstat(int fd, struct stat* st);
bool		renguin_proc_device(uint64 device);
				// R13b PR 5: whether \a device (st_dev as Renguin reports
				// it) is /proc's or /sys's, whose inode numbers are 63-bit
				// path hashes (i386 programs see them folded, ia32.cpp)
bool		renguin_proc_dir_path(int fd, char* path, size_t size);
	// R3a: the /proc path of an open /proc directory of the calling team
bool		renguin_proc_is_dir_fd(int fd);
status_t	renguin_proc_link_vnode(const char* procPath,
				struct vnode** _vnode, uint32* _mountFlags, bool* _exact,
				int32* _recordedMount = NULL, char* recordedPath = NULL,
				size_t recordedPathSize = 0);
	// R3a: the object /proc/<pid>/exe, cwd or root leads to, by vnode
	// (B_BAD_TYPE: procPath is not one of them), with mount flags: the
	// object's own when *_exact (exe), else what to add to those of the
	// mount the table finds it in (the working directory's). For
	// /proc/self/fd/<n>, the mount and namespace path its open() recorded
	// (-1, "": none), all from one lookup of the descriptor
	// (renguin_pin_fd())
bool		renguin_proc_dirfd_refused(int dirfd);
	// (file.cpp) true if dirfd is a /proc directory: the *at() calls that
	// create or change things refuse it with EACCES
int32		renguin_proc_super_magic();
int64		renguin_user_proc_path(int dirfd, uint64 userPath, char* procPath,
				size_t procPathSize);
	// 1 if the user path is a /proc path, 0 if not, or a negative errno

// sysfs.cpp (batch 17, R8): the Linux /sys, generated, read-only, and the
// uevents of NETLINK_KOBJECT_UEVENT. procfs.cpp hands it the /sys paths;
// they are canonical ("/sys/...", no links, no "." or "..").
enum {
	RENGUIN_SYSFS_NONE = 0,
	RENGUIN_SYSFS_DIR,
	RENGUIN_SYSFS_FILE,
	RENGUIN_SYSFS_LINK
};
#define RENGUIN_SYSFS_ATTR_MAX	4096	// Linux's PAGE_SIZE limit
typedef void (*renguin_sysfs_entry_hook)(void* cookie, const char* name,
	uint8 linuxType);
int32		renguin_sysfs_lookup(const char* path, bool followLeaf,
				char* canonical, size_t canonicalSize);
	// RENGUIN_SYSFS_* (NONE: not there), and the canonical path: links on
	// the way, and the last one with followLeaf, are followed
bool		renguin_sysfs_list(const char* path, renguin_sysfs_entry_hook hook,
				void* cookie);
ssize_t		renguin_sysfs_read(const char* path, char* buffer, size_t size);
	// the attribute's content (at most RENGUIN_SYSFS_ATTR_MAX), or -1
bool		renguin_sysfs_readlink(const char* path, char* target, size_t size);
void		renguin_uevent_start();
	// the uevent thread and the hot-plug sources, once (a uevent socket
	// joined a group)
void		renguin_sysfs_uninit();

// net.cpp, for sysfs.cpp
struct renguin_net_interface {
	uint32	index;
	char	name[16];
	uint32	flags;		// Linux IFF_*
	uint32	mtu;
	uint16	type;		// ARPHRD_*
	uint8	address[16];
	uint8	address_length;
};
int32		renguin_net_interface_list(struct renguin_net_interface* list,
				int32 maxCount);
void		renguin_uevent_broadcast(uint32 group, const void* data,
				size_t length);
	// one datagram to every uevent socket in \a group (a bit mask)

// fsops.cpp
int64		renguin_sys_statx(int dirfd, uint64 path, uint64 flags, uint64 mask,
				uint64 buffer);
int64		renguin_sys_statfs(uint64 path, uint64 buffer);
int64		renguin_sys_fstatfs(int fd, uint64 buffer);
int64		renguin_sys_fchmodat(int dirfd, uint64 path, uint64 mode,
				uint64 flags);
int64		renguin_sys_fchmod(int fd, uint64 mode);
int64		renguin_sys_fchownat(int dirfd, uint64 path, uint64 owner,
				uint64 group, uint64 flags);
int64		renguin_sys_fchown(int fd, uint64 owner, uint64 group);
int64		renguin_sys_utimensat(int dirfd, uint64 path, uint64 times,
				uint64 flags);
int64		renguin_sys_futimesat(int dirfd, uint64 path, uint64 times);
int64		renguin_sys_utime(uint64 path, uint64 times);
int64		renguin_sys_linkat(int oldDirFD, uint64 oldPath, int newDirFD,
				uint64 newPath, uint64 flags);
int64		renguin_sys_symlinkat(uint64 target, int dirfd, uint64 path);
int64		renguin_sys_mknodat(int dirfd, uint64 path, uint64 mode,
				uint64 device);
int64		renguin_sys_truncate(uint64 path, int64 length);
int64		renguin_sys_fadvise64(int fd, int64 offset, int64 length,
				uint64 advice);
int64		renguin_sys_readahead(int fd, int64 offset, uint64 count);
int64		renguin_sys_fallocate(int fd, uint64 mode, int64 offset,
				int64 length);
int64		renguin_sys_sync();
int64		renguin_sys_syncfs(int fd);
int64		renguin_sys_flock(int fd, uint64 operation);
int64		renguin_sys_sendfile(int outFD, int inFD, uint64 offset,
				uint64 count);

// sysinfo.cpp
int64		renguin_sys_setresuid(uint64 ruid, uint64 euid, uint64 suid,
				bool setAll);
int64		renguin_sys_setresgid(uint64 rgid, uint64 egid, uint64 sgid,
				bool setAll);
int64		renguin_sys_setfsuid(uint64 uid);
int64		renguin_sys_setfsgid(uint64 gid);
int64		renguin_sys_getgroups(int64 count, uint64 list);
int64		renguin_sys_setgroups(int64 count, uint64 list);
int64		renguin_sys_sysinfo(uint64 buffer);
int64		renguin_sys_times(uint64 buffer);
int64		renguin_sys_getrusage(int64 who, uint64 buffer);
int64		renguin_sys_getpriority(int64 which, int64 who);
int64		renguin_sys_setpriority(int64 which, int64 who, int64 nice);
int64		renguin_sys_sched_getscheduler(int64 pid);
int64		renguin_sys_sched_setscheduler(int64 pid, uint64 policy,
				uint64 param);
int64		renguin_sys_sched_getparam(int64 pid, uint64 param);
int64		renguin_sys_sched_setparam(int64 pid, uint64 param);
int64		renguin_sys_sched_get_priority(uint64 policy, bool maximum);
int64		renguin_sys_sched_rr_get_interval(int64 pid, uint64 interval);
bool		renguin_syscall32(struct iframe* frame);
	// R13b: `int $0x80` of an i386 program (foreign_personality.h)
bool		renguin_call_is_i386(const struct renguin_thread* data);
void		renguin_frame_syscall_args(const struct renguin_thread* data,
				const struct iframe* frame, uint64 args[6]);
uint32		renguin_call_audit_arch(const struct renguin_thread* data);

// ia32.cpp (R13b PR 3): i386 structures converted for the x86-64 handlers
enum {
	RENGUIN_I386_NONE = 0,
	RENGUIN_I386_STAT64, RENGUIN_I386_FSTATAT64, RENGUIN_I386_OLDSTAT,
	RENGUIN_I386_STATFS, RENGUIN_I386_STATFS64, RENGUIN_I386_IOVEC,
	RENGUIN_I386_TIME, RENGUIN_I386_GETTIMEOFDAY, RENGUIN_I386_TIMESPEC_OUT1,
	RENGUIN_I386_NANOSLEEP, RENGUIN_I386_CLOCK_NANOSLEEP, RENGUIN_I386_UTIME,
	RENGUIN_I386_UTIMES, RENGUIN_I386_FUTIMESAT, RENGUIN_I386_UTIMENSAT,
	RENGUIN_I386_TIMES, RENGUIN_I386_RUSAGE1, RENGUIN_I386_WAIT4,
	RENGUIN_I386_WAITID, RENGUIN_I386_SYSINFO, RENGUIN_I386_GETRLIMIT,
	RENGUIN_I386_OLD_GETRLIMIT, RENGUIN_I386_SETRLIMIT,
	RENGUIN_I386_SETITIMER, RENGUIN_I386_GETITIMER, RENGUIN_I386_SELECT,
	RENGUIN_I386_PSELECT6, RENGUIN_I386_PSELECT6_64, RENGUIN_I386_PPOLL,
	RENGUIN_I386_FUTEX, RENGUIN_I386_RT_SIGACTION, RENGUIN_I386_SIGACTION,
	RENGUIN_I386_SIGPROCMASK, RENGUIN_I386_SIGPENDING,
	RENGUIN_I386_SIGSUSPEND, RENGUIN_I386_SIGALTSTACK,
	RENGUIN_I386_SIGTIMEDWAIT, RENGUIN_I386_SIGTIMEDWAIT64,
	RENGUIN_I386_SIGQUEUEINFO, RENGUIN_I386_TGSIGQUEUEINFO,
	RENGUIN_I386_TIMER_CREATE, RENGUIN_I386_TIMER_SETTIME,
	RENGUIN_I386_TIMER_GETTIME, RENGUIN_I386_SENDFILE, RENGUIN_I386_GETDENTS,
	RENGUIN_I386_FCNTL, RENGUIN_I386_FCNTL64, RENGUIN_I386_SENDMSG,
	RENGUIN_I386_RECVMSG, RENGUIN_I386_SENDMMSG, RENGUIN_I386_RECVMMSG,
	RENGUIN_I386_RECVMMSG64, RENGUIN_I386_SETSOCKOPT,
	RENGUIN_I386_GETSOCKOPT, RENGUIN_I386_SECCOMP, RENGUIN_I386_PRCTL,
	RENGUIN_I386_SHMCTL, RENGUIN_I386_MSGCTL, RENGUIN_I386_SEMCTL,
	RENGUIN_I386_MSGSND, RENGUIN_I386_MSGRCV, RENGUIN_I386_SHMAT_IPC,
	RENGUIN_I386_EXECVE, RENGUIN_I386_SIGRETURN, RENGUIN_I386_RT_SIGRETURN,
	RENGUIN_I386_CLONE3, RENGUIN_I386_SEMTIMEDOP, RENGUIN_I386_LLSEEK,
	RENGUIN_I386_SHMAT, RENGUIN_I386_SET_THREAD_AREA,
	RENGUIN_I386_GET_THREAD_AREA, RENGUIN_I386_MODIFY_LDT,
	RENGUIN_I386_GETDENTS64, RENGUIN_I386_STATX
};
struct renguin_i386_call {
	int		kind;			// RENGUIN_I386_*
	bool	nested_ok;		// set by renguin_i386_prepare(): see
							// renguin_thread::compat_nested_ok
	uint64	user[2];		// the program's buffers the converter replaced
	uint64	scratch[2];		// and their x86-64 stand-ins
	uint64	aux[2];
	uint8	narrow[8][28];	// the struct msghdrs as the program gave them
							// (recvmsg: one; recvmmsg: up to 8)
};
int			renguin_i386_translate(int number, uint64 args[6],
				struct renguin_i386_call* call);
	// syscall.cpp: the x86-64 number for an i386 call, its arguments
	// rearranged; or a negative errno
bool		renguin_i386_prepare(struct renguin_i386_call* call, uint64 args[6],
				int64* _result);
int64		renguin_i386_finish(struct renguin_i386_call* call, int64 result);
void		renguin_siginfo_to_i386(const void* in, void* out);
void		renguin_i386_fsave_from_fxsave(const uint8* fxsave, uint8* fsave);
void		renguin_i386_fxsave_from_fsave(const uint8* fsave, uint8* fxsave);
	// signal.cpp: the i386 FSAVE image (112 bytes, the x87 part of
	// struct _fpstate; ptrace's user_i387_struct is its first 108) from an
	// FXSAVE image and back (MXCSR and the XMM registers stay)
int64		renguin_sys_sigreturn_i386(bool rt);
int64		renguin_i386_set_thread_area(uint64 address);
int64		renguin_i386_get_thread_area(uint64 address);
int64		renguin_i386_thread_area_of(Thread* thread, int32 index,
				void* _desc);
				// R13b PR 5: PTRACE_GET_THREAD_AREA of a stopped tracee
int64		renguin_i386_modify_ldt(uint64 function, uint64 address,
				uint64 byteCount);
int64		renguin_i386_clone_tls(uint64 address, unsigned* _slot,
				uint64* _descriptor);
	// ia32_tls.cpp (R13b PR 4): thread areas and the LDT (the kernel's
	// arch/x86/64/ia32_segments.h keeps them)
	// signal.cpp: the i386 sigreturn (119) and rt_sigreturn (173)
uint64		renguin_compat_scratch(size_t size);
	// usermem.cpp: \a size bytes at the top of the thread's scratch area
	// for this call, which renguin_scratch_init() then leaves alone
	// R13b PR 3 (review of #130, note 1): the ABI of the thread's current
	// call is recorded at entry (renguin_thread::i386_call, as Linux's
	// TS_COMPAT), never read from the saved code segment, which a tracer
	// or a sigreturn could change while the call runs
#define RENGUIN_AUDIT_ARCH_X86_64	0xc000003eu
#define RENGUIN_AUDIT_ARCH_I386		0x40000003u
int64		renguin_sys_personality(uint64 persona);
#define RENGUIN_PER_LINUX		0x0000
#define RENGUIN_PER_LINUX32		0x0008
#define RENGUIN_PER_CLEAR_ON_SETID	(0x0400000 | 0x0040000 | 0x0200000 \
									| 0x0100000)
	// READ_IMPLIES_EXEC, ADDR_NO_RANDOMIZE, ADDR_COMPAT_LAYOUT,
	// MMAP_PAGE_ZERO

// poll.cpp
int64		renguin_sys_poll(uint64 fds, uint64 count, int64 timeoutMillis);
int64		renguin_sys_ppoll(uint64 fds, uint64 count, uint64 timeout,
				uint64 mask, uint64 maskSize);
int64		renguin_sys_select(int64 count, uint64 readSet, uint64 writeSet,
				uint64 errorSet, uint64 timeout);
int64		renguin_sys_pselect6(int64 count, uint64 readSet, uint64 writeSet,
				uint64 errorSet, uint64 timeout, uint64 maskData);

// tty.cpp
int64		renguin_sys_ioctl(int fd, uint64 cmd, uint64 arg);

// misc.cpp
int64		renguin_sys_uname(uint64 buffer);
int64		renguin_sys_getrandom(uint64 buffer, uint64 length, uint64 flags);
int64		renguin_sys_clock_gettime(uint64 clockId, uint64 timespec);
int64		renguin_sys_clock_getres(uint64 clockId, uint64 timespec);
int64		renguin_sys_gettimeofday(uint64 timeval, uint64 timezone);
int64		renguin_sys_time(uint64 tloc);
int64		renguin_sys_nanosleep(uint64 request, uint64 remain);
int64		renguin_sys_clock_nanosleep(uint64 clockId, uint64 flags,
				uint64 request, uint64 remain);
int64		renguin_sys_arch_prctl(uint64 code, uint64 addr);
int64		renguin_sys_prctl(int option, uint64 arg2, uint64 arg3,
				uint64 arg4, uint64 arg5);
int64		renguin_sys_sched_yield();

// process.cpp
int64		renguin_sys_getpid();
int64		renguin_sys_gettid();
int64		renguin_sys_getppid();
int64		renguin_sys_getpgid(int64 pid);
int64		renguin_sys_getsid(int64 pid);
int64		renguin_sys_setpgid(int64 pid, int64 pgid);
int64		renguin_sys_setsid();
int64		renguin_sys_getuid();
int64		renguin_sys_capget(uint64 header, uint64 data);
int64		renguin_sys_capset(uint64 header, uint64 data);
bool		renguin_capable(int capability);
	// batch 17 (R1b): whether the calling team has \a capability
	// (CAP_SYS_ADMIN is 21) in its effective set, as capget() reports it;
	// R2: in its own user namespace
void		renguin_current_capabilities(uint64* _permitted,
				uint64* _effective);
	// R2: the calling team's sets, as capget() reports them
int64		renguin_capability_prctl(int option, uint64 arg2);
	// R2: PR_CAPBSET_READ, PR_CAPBSET_DROP, PR_GET/SET_SECUREBITS
void		renguin_setuid_capabilities(uint32 oldReal, uint32 oldEffective,
				uint32 oldSaved);
	// R2: cap_emulate_setxuid() after setuid() & co. inside a namespace
	// (IDs as the namespace sees them)
int64		renguin_sys_geteuid();
int64		renguin_sys_getgid();
int64		renguin_sys_getegid();
int64		renguin_sys_getresuid(uint64 ruid, uint64 euid, uint64 suid);
int64		renguin_sys_getresgid(uint64 rgid, uint64 egid, uint64 sgid);
int64		renguin_sys_kill(int64 pid, int64 signal);
int64		renguin_sys_tgkill(int64 tgid, int64 tid, int64 signal);
int64		renguin_sys_prlimit64(int64 pid, uint64 resource, uint64 newLimit,
				uint64 oldLimit);
int64		renguin_sys_umask(uint64 mask);
int			renguin_signal_to_haiku(int linuxSignal);
int			renguin_signal_from_haiku(int haikuSignal);
void		renguin_siginfo_to_linux(const siginfo_t* info, int linuxSignal,
				void* linuxInfo);
	// R7: Linux's 128-byte siginfo of a Haiku signal (signal.cpp)

#ifdef __cplusplus
}
#endif


#endif	// _RENGUIN_H
