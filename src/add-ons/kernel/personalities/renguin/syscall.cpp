/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * Linux x86-64 system call dispatch.
 *
 * The kernel's system call entry (the foreign-ABI branch in
 * src/system/kernel/arch/x86/64/interrupts.S) calls renguin_syscall() with the
 * thread's iframe whenever a thread of a Linux team makes a system call. The
 * call number is in orig_rax and the arguments are in the Linux registers
 * (rdi, rsi, rdx, r10, r8, r9). The result, or a negative Linux errno, goes
 * back in rax. This is the job of FreeBSD's linux_sysent table and
 * linux_fetch_syscall_args() / linux_set_syscall_retval()
 * (sys/amd64/linux/linux_sysvec.c).
 *
 * Handlers live in file.cpp, mem.cpp, misc.cpp, process.cpp, tty.cpp,
 * exec.cpp, threads.cpp, futex.cpp, signal.cpp, fsops.cpp, poll.cpp,
 * procfs.cpp and sysinfo.cpp; this
 * file routes to them. Anything not implemented returns -ENOSYS and is logged
 * once per team and call number. The numbers are checked against
 * abi/linux_syscall_names.h (generated from FreeBSD's syscalls.master) by
 * tools/check-syscall-numbers.py.
 */


#include "renguin.h"
#include "linux_defs.h"

#include <string.h>

#include <algorithm>

#include <KernelExport.h>
#include <driver_settings.h>

#include <arch/x86/64/descriptors.h>
#include <arch/x86/64/iframe.h>
#include <team.h>
#include <thread.h>
#include <util/atomic.h>

#include <stdio.h>
#include <stdlib.h>

#include "abi/linux_syscall_names.h"


//#define TRACE_RENGUIN_SYSCALL
#ifdef TRACE_RENGUIN_SYSCALL
#	define TRACE(x...) dprintf("renguin syscall: " x)
#else
#	define TRACE(x...) ;
#endif


// Linux x86-64 system call numbers (arch/x86/entry/syscalls/syscall_64.tbl).
enum {
	LINUX_read				= 0,
	LINUX_write				= 1,
	LINUX_open				= 2,
	LINUX_close				= 3,
	LINUX_stat				= 4,
	LINUX_fstat				= 5,
	LINUX_lstat				= 6,
	LINUX_poll				= 7,
	LINUX_lseek				= 8,
	LINUX_mmap				= 9,
	LINUX_mprotect			= 10,
	LINUX_munmap			= 11,
	LINUX_brk				= 12,
	LINUX_rt_sigaction		= 13,
	LINUX_rt_sigprocmask	= 14,
	LINUX_rt_sigreturn		= 15,
	LINUX_ioctl				= 16,
	LINUX_pread64			= 17,
	LINUX_pwrite64			= 18,
	LINUX_readv				= 19,
	LINUX_writev			= 20,
	LINUX_access			= 21,
	LINUX_pipe				= 22,
	LINUX_select			= 23,
	LINUX_sched_yield		= 24,
	LINUX_mremap			= 25,
	LINUX_msync				= 26,
	LINUX_madvise			= 28,
	LINUX_mincore			= 27,
	LINUX_dup				= 32,
	LINUX_dup2				= 33,
	LINUX_pause				= 34,
	LINUX_nanosleep			= 35,
	LINUX_getitimer			= 36,
	LINUX_alarm				= 37,
	LINUX_setitimer			= 38,
	LINUX_getpid			= 39,
	LINUX_sendfile			= 40,
	LINUX_socket			= 41,
	LINUX_connect			= 42,
	LINUX_accept			= 43,
	LINUX_sendto			= 44,
	LINUX_recvfrom			= 45,
	LINUX_sendmsg			= 46,
	LINUX_recvmsg			= 47,
	LINUX_shutdown			= 48,
	LINUX_bind				= 49,
	LINUX_listen			= 50,
	LINUX_getsockname		= 51,
	LINUX_getpeername		= 52,
	LINUX_socketpair		= 53,
	LINUX_setsockopt		= 54,
	LINUX_getsockopt		= 55,
	LINUX_clone				= 56,
	LINUX_fork				= 57,
	LINUX_vfork				= 58,
	LINUX_execve			= 59,
	LINUX_exit				= 60,
	LINUX_wait4				= 61,
	LINUX_kill				= 62,
	LINUX_uname				= 63,
	LINUX_fcntl				= 72,
	LINUX_flock				= 73,
	LINUX_fsync				= 74,
	LINUX_fdatasync			= 75,
	LINUX_truncate			= 76,
	LINUX_ftruncate			= 77,
	LINUX_getcwd			= 79,
	LINUX_chdir				= 80,
	LINUX_fchdir			= 81,
	LINUX_rename			= 82,
	LINUX_mkdir				= 83,
	LINUX_rmdir				= 84,
	LINUX_creat				= 85,
	LINUX_link				= 86,
	LINUX_unlink			= 87,
	LINUX_symlink			= 88,
	LINUX_readlink			= 89,
	LINUX_chmod				= 90,
	LINUX_fchmod			= 91,
	LINUX_chown				= 92,
	LINUX_fchown			= 93,
	LINUX_lchown			= 94,
	LINUX_umask				= 95,
	LINUX_gettimeofday		= 96,
	LINUX_getrlimit			= 97,
	LINUX_getrusage			= 98,
	LINUX_sysinfo			= 99,
	LINUX_times				= 100,
	LINUX_ptrace			= 101,		// R7 (ptrace.cpp)
	LINUX_getuid			= 102,
	LINUX_getgid			= 104,
	LINUX_setuid			= 105,
	LINUX_setgid			= 106,
	LINUX_geteuid			= 107,
	LINUX_getegid			= 108,
	LINUX_setpgid			= 109,
	LINUX_getppid			= 110,
	LINUX_getpgrp			= 111,
	LINUX_setsid			= 112,
	LINUX_setreuid			= 113,
	LINUX_setregid			= 114,
	LINUX_getgroups			= 115,
	LINUX_setgroups			= 116,
	LINUX_setresuid			= 117,
	LINUX_getresuid			= 118,
	LINUX_setresgid			= 119,
	LINUX_getresgid			= 120,
	LINUX_getpgid			= 121,
	LINUX_setfsuid			= 122,
	LINUX_setfsgid			= 123,
	LINUX_getsid			= 124,
	LINUX_capget			= 125,
	LINUX_capset			= 126,
	LINUX_rt_sigpending		= 127,
	LINUX_rt_sigtimedwait	= 128,
	LINUX_rt_sigqueueinfo	= 129,
	LINUX_rt_sigsuspend		= 130,
	LINUX_sigaltstack		= 131,
	LINUX_utime				= 132,
	LINUX_mknod				= 133,
	LINUX_personality		= 135,
	LINUX_statfs			= 137,
	LINUX_fstatfs			= 138,
	LINUX_getpriority		= 140,
	LINUX_setpriority		= 141,
	LINUX_sched_setparam	= 142,
	LINUX_sched_getparam	= 143,
	LINUX_sched_setscheduler = 144,
	LINUX_sched_getscheduler = 145,
	LINUX_sched_get_priority_max = 146,
	LINUX_sched_get_priority_min = 147,
	LINUX_sched_rr_get_interval = 148,
	LINUX_mlock				= 149,
	LINUX_munlock			= 150,
	LINUX_mlockall			= 151,
	LINUX_munlockall		= 152,
	LINUX_pivot_root		= 155,
	LINUX_prctl				= 157,
	LINUX_modify_ldt		= 154,
	LINUX_arch_prctl		= 158,
	LINUX_setrlimit			= 160,
	LINUX_chroot			= 161,
	LINUX_sync				= 162,
	LINUX_mount				= 165,
	LINUX_umount2			= 166,
	LINUX_gettid			= 186,
	LINUX_readahead			= 187,
	LINUX_setxattr			= 188,
	LINUX_lsetxattr			= 189,
	LINUX_fsetxattr			= 190,
	LINUX_getxattr			= 191,
	LINUX_lgetxattr			= 192,
	LINUX_fgetxattr			= 193,
	LINUX_listxattr			= 194,
	LINUX_llistxattr		= 195,
	LINUX_flistxattr		= 196,
	LINUX_removexattr		= 197,
	LINUX_lremovexattr		= 198,
	LINUX_fremovexattr		= 199,
	LINUX_tkill				= 200,
	LINUX_time				= 201,
	LINUX_futex				= 202,
	LINUX_sched_setaffinity	= 203,
	LINUX_sched_getaffinity	= 204,
	LINUX_set_thread_area	= 205,
	LINUX_get_thread_area	= 211,
	LINUX_epoll_create		= 213,
	LINUX_getdents64		= 217,
	LINUX_set_tid_address	= 218,
	LINUX_fadvise64			= 221,
	LINUX_clock_gettime		= 228,
	LINUX_clock_getres		= 229,
	LINUX_clock_nanosleep	= 230,
	LINUX_exit_group		= 231,
	LINUX_epoll_wait		= 232,
	LINUX_epoll_ctl			= 233,
	LINUX_tgkill			= 234,
	LINUX_utimes			= 235,
	LINUX_inotify_init		= 253,
	LINUX_inotify_add_watch	= 254,
	LINUX_inotify_rm_watch	= 255,
	LINUX_openat			= 257,
	LINUX_mkdirat			= 258,
	LINUX_mknodat			= 259,
	LINUX_fchownat			= 260,
	LINUX_futimesat			= 261,
	LINUX_newfstatat		= 262,
	LINUX_unlinkat			= 263,
	LINUX_renameat			= 264,
	LINUX_linkat			= 265,
	LINUX_symlinkat			= 266,
	LINUX_readlinkat		= 267,
	LINUX_fchmodat			= 268,
	LINUX_faccessat			= 269,
	LINUX_pselect6			= 270,
	LINUX_ppoll				= 271,
	LINUX_unshare			= 272,
	LINUX_set_robust_list	= 273,
	LINUX_get_robust_list	= 274,
	LINUX_sync_file_range	= 277,
	LINUX_utimensat			= 280,
	LINUX_epoll_pwait		= 281,
	LINUX_signalfd			= 282,
	LINUX_timerfd_create	= 283,
	LINUX_eventfd			= 284,
	LINUX_fallocate			= 285,
	LINUX_timerfd_settime	= 286,
	LINUX_timerfd_gettime	= 287,
	LINUX_accept4			= 288,
	LINUX_signalfd4			= 289,
	LINUX_eventfd2			= 290,
	LINUX_epoll_create1		= 291,
	LINUX_dup3				= 292,
	LINUX_preadv			= 295,
	LINUX_pwritev			= 296,
	LINUX_pipe2				= 293,
	LINUX_inotify_init1		= 294,
	LINUX_rt_tgsigqueueinfo	= 297,
	LINUX_recvmmsg			= 299,
	LINUX_prlimit64			= 302,
	LINUX_name_to_handle_at	= 303,
	LINUX_open_by_handle_at	= 304,
	LINUX_syncfs			= 306,
	LINUX_sendmmsg			= 307,
	LINUX_setns				= 308,
	LINUX_getcpu			= 309,
	LINUX_process_vm_readv	= 310,		// R7 (ptrace.cpp)
	LINUX_process_vm_writev	= 311,
	LINUX_renameat2			= 316,
	LINUX_seccomp			= 317,
	LINUX_getrandom			= 318,
	LINUX_memfd_create		= 319,
	LINUX_membarrier		= 324,
	LINUX_mlock2			= 325,
	LINUX_preadv2			= 327,
	LINUX_pwritev2			= 328,
	LINUX_copy_file_range	= 326,
	LINUX_statx				= 332,
	LINUX_rseq				= 334,
	LINUX_waitid			= 247,
	LINUX_sethostname		= 170,
	LINUX_setdomainname		= 171,
	LINUX_pidfd_send_signal	= 424,
	LINUX_pidfd_open		= 434,
	LINUX_clone3			= 435,
	LINUX_pidfd_getfd		= 438,
	LINUX_close_range		= 436,
	LINUX_openat2			= 437,
	LINUX_faccessat2		= 439,
	LINUX_epoll_pwait2		= 441,
	LINUX_futex_waitv		= 449,	// R16 PR 2
	LINUX_fchmodat2			= 452,
	LINUX_shmget			= 29,
	LINUX_shmat				= 30,
	LINUX_shmctl			= 31,
	LINUX_semget			= 64,
	LINUX_semop				= 65,
	LINUX_semctl			= 66,
	LINUX_shmdt				= 67,
	LINUX_msgget			= 68,
	LINUX_msgsnd			= 69,
	LINUX_msgrcv			= 70,
	LINUX_msgctl			= 71,
	LINUX_semtimedop		= 220,
	LINUX_timer_create		= 222,
	LINUX_timer_settime		= 223,
	LINUX_timer_gettime		= 224,
	LINUX_timer_getoverrun	= 225,
	LINUX_timer_delete		= 226,
	// R19: calls refused on purpose or answered without effect (see the
	// dispatch below and COVERAGE.md)
	LINUX_splice				= 275,
	LINUX_tee					= 276,
	LINUX_vmsplice				= 278,
	LINUX_getdents				= 78,
	LINUX_restart_syscall		= 219,
	LINUX_sched_setattr			= 314,
	LINUX_sched_getattr			= 315,
	LINUX_execveat				= 322,
	LINUX_mq_open				= 240,
	LINUX_mq_unlink				= 241,
	LINUX_mq_timedsend			= 242,
	LINUX_mq_timedreceive		= 243,
	LINUX_mq_notify				= 244,
	LINUX_mq_getsetattr			= 245,
	LINUX_syslog				= 103,
	LINUX_ustat					= 136,
	LINUX_sysfs					= 139,
	LINUX_vhangup				= 153,
	LINUX_sysctl				= 156,
	LINUX_adjtimex				= 159,
	LINUX_acct					= 163,
	LINUX_settimeofday			= 164,
	LINUX_swapon				= 167,
	LINUX_swapoff				= 168,
	LINUX_reboot				= 169,
	LINUX_iopl					= 172,
	LINUX_ioperm				= 173,
	LINUX_init_module			= 175,
	LINUX_delete_module			= 176,
	LINUX_quotactl				= 179,
	LINUX_io_setup				= 206,
	LINUX_io_destroy			= 207,
	LINUX_io_getevents			= 208,
	LINUX_io_submit				= 209,
	LINUX_io_cancel				= 210,
	LINUX_lookup_dcookie		= 212,
	LINUX_remap_file_pages		= 216,
	LINUX_clock_settime			= 227,
	LINUX_mbind					= 237,
	LINUX_set_mempolicy			= 238,
	LINUX_get_mempolicy			= 239,
	LINUX_kexec_load			= 246,
	LINUX_add_key				= 248,
	LINUX_request_key			= 249,
	LINUX_keyctl				= 250,
	LINUX_ioprio_set			= 251,
	LINUX_ioprio_get			= 252,
	LINUX_migrate_pages			= 256,
	LINUX_move_pages			= 279,
	LINUX_perf_event_open		= 298,
	LINUX_fanotify_init			= 300,
	LINUX_fanotify_mark			= 301,
	LINUX_clock_adjtime			= 305,
	LINUX_kcmp					= 312,
	LINUX_finit_module			= 313,
	LINUX_kexec_file_load		= 320,
	LINUX_bpf					= 321,
	LINUX_userfaultfd			= 323,
	LINUX_pkey_mprotect			= 329,
	LINUX_pkey_alloc			= 330,
	LINUX_pkey_free				= 331,
	LINUX_io_pgetevents			= 333,
	LINUX_io_uring_setup		= 425,
	LINUX_io_uring_enter		= 426,
	LINUX_io_uring_register		= 427,
	LINUX_open_tree				= 428,
	LINUX_move_mount			= 429,
	LINUX_fsopen				= 430,
	LINUX_fsconfig				= 431,
	LINUX_fsmount				= 432,
	LINUX_fspick				= 433,
	LINUX_process_madvise		= 440,
	LINUX_mount_setattr			= 442,
	LINUX_quotactl_fd			= 443,
	LINUX_landlock_create_ruleset	= 444,
	LINUX_landlock_add_rule		= 445,
	LINUX_landlock_restrict_self	= 446,
	LINUX_memfd_secret			= 447,
	LINUX_process_mrelease		= 448,
	LINUX_set_mempolicy_home_node	= 450,
	LINUX_cachestat				= 451,
	LINUX_map_shadow_stack		= 453,
};


struct renguin_team*
renguin_current_team()
{
	return (renguin_team*)thread_get_current_thread()->team->personality_data;
}


static void
log_unimplemented(uint64 number)
{
	// Log each missing call once per team: a loop calling it would
	// otherwise flood the syslog. A small bitmap is enough for the table.
	static team_id sLastTeam = -1;
	static uint64 sLogged[(LINUX_SYSCALL_COUNT + 63) / 64];

	team_id team = thread_get_current_thread()->team->id;
	if (team != sLastTeam) {
		sLastTeam = team;
		memset(sLogged, 0, sizeof(sLogged));
	}
	if (number < LINUX_SYSCALL_COUNT) {
		uint64 bit = (uint64)1 << (number % 64);
		if ((sLogged[number / 64] & bit) != 0)
			return;
		sLogged[number / 64] |= bit;
	}

	const char* name = number < LINUX_SYSCALL_COUNT
		? kLinuxSyscallNames[number] : NULL;
	dprintf("renguin: team %" B_PRId32 ": unimplemented Linux syscall %"
		B_PRIu64 " (%s)\n", team, number, name != NULL ? name : "?");
}


/*!	Opt-in system call trace, for diagnosing Linux programs. In
	~/config/settings/kernel/drivers/renguin (or the system settings):
	  trace_errors <pattern>	every call that returns an error (EAGAIN and
							EINTR excepted)
	  trace_all <pattern>		every call, also when it starts (to see
							where a thread blocks)
	  trace_process <pattern>	only processes, threads and descriptor
							passing (clone, fork, execve, wait4,
							socketpair, sendmsg, recvmsg, dup2/3, kill),
							in every matching process
	of the Linux programs whose command line (read from the program's own
	argument strings; the team's args stop at 64 characters) contains
	<pattern> (quote it: driver settings split at "="; a leading "^"
	anchors it at the start), with the first
	three arguments and the result, to the syslog. At most 4000 lines per
	boot; trace_all follows only the first matching process and leaves out
	successful file lookups, clocks, getpid/gettid, getrandom, mremap and
	ENOENT path searches. Read again at every exec of a Linux program, so it can
	be changed without restarting. Off by default.

	"trace_buffer true" (with any of the above) keeps the lines in memory,
	with a millisecond time stamp, instead of writing each to the syslog as
	it happens, and writes them out when the traced process ends (up to
	16000 lines). Writing every line at once slows the traced program down
	so much that timing-dependent problems disappear: Linux Chrome's child
	processes worked under trace_all and failed without it.
*/
static char sTracePattern[64];
static bool sTraceAll;
static bool sTraceProcess;
static int32 sTraceGeneration = 1;
static bool sTraceBuffer;

static const int32 kTraceBufferLines = 16000;
static const size_t kTraceLineSize = 176;
static char* sTraceRing;
static int32 sTraceRingCount;
static spinlock sTraceRingLock = B_SPINLOCK_INITIALIZER;


//!	Writes a trace line, or keeps it for later (trace_buffer).
static void
trace_emit(const char* line)
{
	if (!sTraceBuffer) {
		dprintf("%s", line);
		return;
	}
	if (sTraceRing == NULL) {
		char* ring = (char*)malloc(kTraceBufferLines * kTraceLineSize);
		if (ring == NULL || atomic_pointer_test_and_set(&sTraceRing, ring,
				(char*)NULL) != NULL) {
			free(ring);
		}
		if (sTraceRing == NULL) {
			dprintf("%s", line);
			return;
		}
	}
	cpu_status state = disable_interrupts();
	acquire_spinlock(&sTraceRingLock);
	if (sTraceRingCount < kTraceBufferLines) {
		snprintf(sTraceRing + sTraceRingCount * kTraceLineSize,
			kTraceLineSize, "%" B_PRId64 " %s", system_time() / 1000, line);
		sTraceRingCount++;
	}
	release_spinlock(&sTraceRingLock);
	restore_interrupts(state);
}


/*!	A team went away: with trace_buffer, write out what was kept when it
	was a traced one.
*/
void
renguin_trace_team_released(renguin_team* data)
{
	if (data == NULL || data->trace_match != 1 || sTraceRing == NULL)
		return;
	dprintf("renguin trace: buffered lines follow (ms since boot first)\n");
	for (int32 i = 0; i < kTraceBufferLines; i++) {
		cpu_status state = disable_interrupts();
		acquire_spinlock(&sTraceRingLock);
		bool more = i < sTraceRingCount;
		char line[kTraceLineSize];
		if (more)
			memcpy(line, sTraceRing + i * kTraceLineSize, kTraceLineSize);
		release_spinlock(&sTraceRingLock);
		restore_interrupts(state);
		if (!more)
			break;
		line[kTraceLineSize - 1] = '\0';
		dprintf("renguin trace: @%s", line);
	}
	cpu_status state = disable_interrupts();
	acquire_spinlock(&sTraceRingLock);
	sTraceRingCount = 0;
	release_spinlock(&sTraceRingLock);
	restore_interrupts(state);
	dprintf("renguin trace: end of buffered lines\n");
}


void
renguin_reload_trace_settings()
{
	char pattern[sizeof(sTracePattern)] = "";
	bool all = false;
	bool process = false;
	bool buffer = false;
	bool xattrs = true;
	bool hardlinkCopy = true;
	bool linuxUser = true;
	bool ptraceRestricted = true;
	// step 2c: the device classes a confined sandbox may open
	uint32 deviceClasses = RENGUIN_DEVICE_GAMEPAD | RENGUIN_DEVICE_SOUND
		| RENGUIN_DEVICE_DRI;
	if (void* handle = load_driver_settings("renguin")) {
		// not trace settings, but read as often (at every exec)
		xattrs = get_driver_boolean_parameter(handle, "xattrs", true, true);
		hardlinkCopy = get_driver_boolean_parameter(handle, "hardlink_copy",
			true, true);
		linuxUser = get_driver_boolean_parameter(handle, "linux_user", true,
			true);
		// R7: Yama's ptrace_scope 1 (on) or 0 (off)
		ptraceRestricted = get_driver_boolean_parameter(handle,
			"ptrace_restricted", true, true);
		buffer = get_driver_boolean_parameter(handle, "trace_buffer", false,
			true);
		static const struct {
			const char*	key;
			uint32		deviceClass;
			bool		fallback;
		} kDeviceSwitches[] = {
			{ "sandbox_gamepad", RENGUIN_DEVICE_GAMEPAD, true },
			{ "sandbox_sound", RENGUIN_DEVICE_SOUND, true },
			{ "sandbox_dri", RENGUIN_DEVICE_DRI, true },
			{ "sandbox_video", RENGUIN_DEVICE_VIDEO, false },
		};
		deviceClasses = 0;
		for (size_t i = 0; i < B_COUNT_OF(kDeviceSwitches); i++) {
			if (get_driver_boolean_parameter(handle, kDeviceSwitches[i].key,
					kDeviceSwitches[i].fallback, true)) {
				deviceClasses |= kDeviceSwitches[i].deviceClass;
			}
		}
		const char* value = get_driver_parameter(handle, "trace_all", NULL,
			NULL);
		process = false;
		if (value != NULL)
			all = true;
		else if ((value = get_driver_parameter(handle, "trace_process", NULL,
				NULL)) != NULL) {
			all = process = true;
		} else
			value = get_driver_parameter(handle, "trace_errors", NULL, NULL);
		if (value != NULL)
			strlcpy(pattern, value, sizeof(pattern));
		unload_driver_settings(handle);
	}
	renguin_xattr_settings(xattrs);
	renguin_hardlink_settings(hardlinkCopy);
	renguin_user_settings(linuxUser);
	renguin_ptrace_settings(ptraceRestricted);
	renguin_device_settings(deviceClasses);
	if (strcmp(pattern, sTracePattern) != 0 || all != sTraceAll
		|| process != sTraceProcess || buffer != sTraceBuffer) {
		dprintf("renguin: system call trace %s%s%s\n",
			pattern[0] != '\0' ? (all ? "of all calls" : "of errors") : "off",
			pattern[0] != '\0' ? " for " : "", pattern);
		sTraceAll = all;
		sTraceProcess = process;
		sTraceBuffer = buffer;
		strlcpy(sTracePattern, pattern, sizeof(sTracePattern));
		atomic_add(&sTraceGeneration, 1);
	}
}


static void
trace_call(uint64 number, uint64 a1, uint64 a2, uint64 a3, int64 result,
	bool entering = false)
{
	if (sTracePattern[0] == '\0' || (entering && !sTraceAll))
		return;
	if (!sTraceAll && (result >= 0 || result == -LX_EAGAIN
			|| result == -LX_EINTR)) {
		return;
	}
	if (sTraceProcess) {
		// trace_process: processes, threads and descriptor passing only
		switch (number) {
			case LINUX_clone: case LINUX_clone3: case LINUX_fork:
			case LINUX_vfork: case LINUX_execve: case LINUX_wait4:
			case LINUX_waitid: case LINUX_close_range:
			case LINUX_socketpair: case LINUX_sendmsg: case LINUX_recvmsg:
			case LINUX_dup2: case LINUX_dup3: case LINUX_kill:
			case LINUX_tgkill: case LINUX_tkill:
				break;
			default:
				return;
		}
	} else if (sTraceAll && (entering || result >= 0)) {
		// Leave out the calls that succeed in great numbers and say
		// little (memory, file lookups, clocks); their errors still show.
		switch (number) {
			case LINUX_open: case LINUX_openat: case LINUX_stat:
			case LINUX_fstat: case LINUX_lstat: case LINUX_newfstatat:
			case LINUX_access: case LINUX_faccessat: case LINUX_readlink:
			case LINUX_getpid: case LINUX_gettid: case LINUX_clock_gettime:
			case LINUX_getrandom:
				return;
		}
	}
	if (sTraceAll && (number == LINUX_mremap
			|| (!entering && result == -LX_ENOENT))) {
		// path searches, and musl's pthread_getattr_np(), which probes the
		// main thread's stack with one mremap() per page (mem.cpp)
		return;
	}
	Thread* thread = thread_get_current_thread();
	renguin_team* data = (renguin_team*)thread->team->personality_data;
	if (data == NULL)
		return;
	int32 generation = atomic_get(&sTraceGeneration);
	if (data->trace_generation != generation) {
		// The command line from the program's own argument strings (the
		// team's args are cut at 64 characters), once per team and setting.
		char commandLine[1024];
		size_t length = data->arg_end > data->arg_start
			? std::min((size_t)(data->arg_end - data->arg_start),
				sizeof(commandLine) - 1) : 0;
		if (length == 0 || renguin_copy_in(commandLine, data->arg_start,
				length) != B_OK) {
			length = 0;
		}
		for (size_t i = 0; i < length; i++) {
			if (commandLine[i] == '\0')
				commandLine[i] = ' ';
		}
		commandLine[length] = '\0';
		// "trace_all": only the first matching process (a program that
		// starts many alike would use up the record before it is useful)
		static team_id sTracedTeam = -1;
		// a leading '^' anchors the pattern at the start of the command line
		bool match = sTracePattern[0] == '^'
			? strncmp(commandLine, sTracePattern + 1,
				strlen(sTracePattern + 1)) == 0
			: strstr(commandLine, sTracePattern) != NULL;
		if (match && sTraceAll && !sTraceProcess) {
			team_id id = thread->team->id;
			team_id previous = atomic_test_and_set(&sTracedTeam, id, -1);
			if (previous != -1 && previous != id)
				match = false;
		}
		data->trace_match = match ? 1 : -1;
		data->trace_generation = generation;
	}
	if (data->trace_match != 1)
		return;
	static int32 sTraced = 0;
	if (atomic_add(&sTraced, 1) >= (sTraceBuffer ? kTraceBufferLines : 4000))
		return;
	const char* name = number < LINUX_SYSCALL_COUNT
		? kLinuxSyscallNames[number] : NULL;
	// the path argument of the calls that take one, for reading the trace
	char path[96] = "";
	uint64 pathArgument = 0;
	switch (number) {
		case LINUX_open: case LINUX_stat: case LINUX_lstat:
		case LINUX_access: case LINUX_readlink: case LINUX_execve:
			pathArgument = a1;
			break;
		case LINUX_openat: case LINUX_newfstatat: case 267:	// readlinkat
		case LINUX_faccessat:
			pathArgument = a2;
			break;
	}
	if (pathArgument != 0
		&& renguin_copy_string_in(path, pathArgument, sizeof(path)) < 0) {
		path[0] = '\0';
	}
	char line[kTraceLineSize];
	if (entering) {
		// (with trace_all: shows the call a thread blocks in)
		snprintf(line, sizeof(line), "renguin trace: %" B_PRId32 ":%"
			B_PRId32 " > %s(%#" B_PRIx64 ", %#" B_PRIx64 ", %#" B_PRIx64
			")%s%s\n", thread->team->id, thread->id,
			name != NULL ? name : "?", a1, a2, a3,
			path[0] != '\0' ? " " : "", path);
	} else {
		snprintf(line, sizeof(line), "renguin trace: %" B_PRId32 ":%"
			B_PRId32 " %s(%#" B_PRIx64 ", %#" B_PRIx64 ", %#" B_PRIx64
			") = %" B_PRId64 "%s%s\n", thread->team->id, thread->id,
			name != NULL ? name : "?", a1, a2, a3, result,
			path[0] != '\0' ? " " : "", path);
	}
	trace_emit(line);
}

/*!	R4: the pid arguments of the calls that name another process, read as
	numbers of the caller's PID namespace (0 and negative values keep their
	meaning: the caller, or a group). kill(), tgkill(), wait*(), waitid()
	and clone() translate their own (process.cpp, exec.cpp).
*/
static int64
translate_pid_arguments(int number, uint64* a1, uint64* a2)
{
	uint64* first = NULL;
	uint64* second = NULL;
	switch (number) {
		case LINUX_getpgid:
		case LINUX_getsid:
		case LINUX_get_robust_list:
		case LINUX_sched_getaffinity:
		case LINUX_sched_setaffinity:
		case LINUX_sched_getscheduler:
		case LINUX_sched_setscheduler:
		case LINUX_sched_getparam:
		case LINUX_sched_setparam:
		case LINUX_sched_rr_get_interval:
		case LINUX_sched_getattr:
		case LINUX_sched_setattr:
		case LINUX_prlimit64:
		case LINUX_rt_sigqueueinfo:
			first = a1;
			break;
		case LINUX_setpgid:
		case LINUX_rt_tgsigqueueinfo:
			first = a1;
			second = a2;
			break;
		case LINUX_getpriority:
		case LINUX_setpriority:
			// PRIO_PROCESS and PRIO_PGRP name a pid; PRIO_USER a uid
			if ((int32)*a1 == 0 || (int32)*a1 == 1)
				first = a2;
			break;
		default:
			return 0;
	}
	uint64* arguments[2] = { first, second };
	for (int i = 0; i < 2; i++) {
		if (arguments[i] == NULL || (int32)*arguments[i] <= 0)
			continue;
		int32 host = renguin_pid_host((int32)*arguments[i]);
		if (host < 0)
			return -LX_ESRCH;
		*arguments[i] = (uint64)(uint32)host;
	}
	return 0;
}


/*!	fix/scratch-window-hardening: an argument of the call that points into
	the team's kernel-only window (the scratch areas, usermem.cpp) is
	replaced by an address of the window where Renguin never puts an area
	and the program cannot map anything. The program has no memory in the
	window, so no pointer it passes may name it: during a call that uses
	scratch space the thread may copy to and from its own area (its permit,
	vm.cpp), and the call must not write the program's bytes there.
	Replaced, not refused: the call's unused argument registers hold
	whatever the program left in them, and only the arguments a handler
	uses matter.
	Kept as given: the arguments that are not pointers but may be large
	numbers (offsets, lengths, counts; PR #102 review, finding 3), and the
	memory calls' addresses, which those calls do not copy through and
	check against the window themselves (mem.cpp, ipc.cpp, B_KERNEL_AREA).
	Any other integer argument in the window's randomised 4 GiB range from
	0x7a0000000000 would be replaced, and the call would see a different
	number: a correctness limit (no call takes such a value in practice),
	not a security one. A full table of each call's pointer arguments is a
	follow-up (strace's tables would be the source, but they are LGPL:
	M-6, not for the MIT core).
*/
static void
replace_window_arguments(int number, uint64* arguments)
{
	uint32 keep = 0;
		// bit i: argument i + 1 is kept as given
	switch (number) {
		case LINUX_lseek:
		case LINUX_truncate:
		case LINUX_ftruncate:
		case LINUX_shmget:
			keep = 1 << 1;
			break;
		case LINUX_pread64:
		case LINUX_pwrite64:
		case LINUX_sendfile:
			keep = 1 << 3;
			break;
		case LINUX_preadv:
		case LINUX_pwritev:
		case LINUX_preadv2:
		case LINUX_pwritev2:
			keep = (1 << 3) | (1 << 4);		// the position's two halves
			break;
		case LINUX_fallocate:
			keep = (1 << 2) | (1 << 3);
			break;
		case LINUX_fadvise64:
		case LINUX_readahead:
		case LINUX_sync_file_range:
			keep = (1 << 1) | (1 << 2);
			break;
		case LINUX_copy_file_range:
			keep = 1 << 4;
			break;
		case LINUX_mmap:
			keep = (1 << 0) | (1 << 1) | (1 << 5);
			break;
		case LINUX_munmap:
		case LINUX_mprotect:
		case LINUX_madvise:
		case LINUX_msync:
		case LINUX_mincore:
		case LINUX_mlock:
		case LINUX_munlock:
		case LINUX_mlock2:
		case LINUX_pkey_mprotect:
			keep = (1 << 0) | (1 << 1);
			break;
		case LINUX_brk:
		case LINUX_shmdt:
			keep = 1 << 0;
			break;
		case LINUX_mremap:
			keep = (1 << 0) | (1 << 1) | (1 << 2) | (1 << 4);
			break;
		case LINUX_shmat:
			keep = 1 << 1;
			break;
	}
	for (int i = 0; i < 6; i++) {
		if ((keep & (1 << i)) == 0
			&& renguin_in_scratch_window(arguments[i], 1)) {
			arguments[i] = renguin_scratch_window_poison();
		}
	}
}


/*!	R13b: whether the thread's current call is an i386 one: it came
	through `int $0x80` of an i386 program (renguin_syscall32()). The ABI is
	never taken from personality() (review of #129), and, since PR 3, not
	from the saved code segment either (review of #130, note 1): it is
	recorded at entry, as Linux's TS_COMPAT, so a tracer or a sigreturn
	changing CS during the call cannot make seccomp check one ABI while the
	other runs. A thread without data of its own makes only x86-64 calls
	(renguin_syscall32() refuses i386 ones without data).
*/
bool
renguin_call_is_i386(const renguin_thread* data)
{
	return data != NULL && data->i386_call;
}


/*!	R13b: the six arguments of the call in \a frame, as the ABI passes
	them: rdi, rsi, rdx, r10, r8, r9 (x86-64), or ebx, ecx, edx, esi, edi,
	ebp zero-extended (i386, Linux's do_int80_syscall_32()).
*/
void
renguin_frame_syscall_args(const renguin_thread* data,
	const struct iframe* frame, uint64 args[6])
{
	if (renguin_call_is_i386(data)) {
		args[0] = (uint32)frame->bx;
		args[1] = (uint32)frame->cx;
		args[2] = (uint32)frame->dx;
		args[3] = (uint32)frame->si;
		args[4] = (uint32)frame->di;
		args[5] = (uint32)frame->bp;
	} else {
		args[0] = frame->di;
		args[1] = frame->si;
		args[2] = frame->dx;
		args[3] = frame->r10;
		args[4] = frame->r8;
		args[5] = frame->r9;
	}
}


uint32
renguin_call_audit_arch(const renguin_thread* data)
{
	return renguin_call_is_i386(data) ? RENGUIN_AUDIT_ARCH_I386
		: RENGUIN_AUDIT_ARCH_X86_64;
}


/*!	R13b: an i386 call as the x86-64 call that does the same (numbers from
	FreeBSD's linux32 syscalls.master at
	b50c2ed425e85abfc652f7c5b7d6e2f8537727a1, BSD-3-Clause, facts of the
	ABI). PR 2 had the first 23; PR 3 has the rest that have an x86-64
	counterpart, with:
	- the arguments rearranged: 64-bit offsets split over two registers
	  (low word first) joined, the socketcall and ipc multiplexers'
	  sub-calls and their argument arrays read (once), old calls' argument
	  structures (mmap, select) read;
	- int arguments the x86-64 handler reads as 64-bit values (pids,
	  offsets, clock IDs, timeouts) sign-extended, since int $0x80 gives
	  them zero-extended;
	- \a call naming the converter for structures whose i386 layout
	  differs (ia32.cpp).
	Returns the x86-64 number, or a negative errno: -ENOSYS for calls
	without a counterpart (the vm86 calls, the 16-bit ID calls) and for
	those that come with later PRs. The i386-only calls set_thread_area,
	get_thread_area and modify_ldt (PR 4) are converters of their own
	(ia32_tls.cpp) and give the number of the x86-64 call of the name.
*/
int
renguin_i386_translate(int number, uint64 args[6], renguin_i386_call* call)
{
	#define SX(i)	(args[i] = (uint64)(int64)(int32)args[i])
	#define JOIN(low, high)	((uint64)(uint32)args[low] \
		| ((uint64)(uint32)args[high] << 32))
	#define KIND(k)	(call->kind = (k))
	memset(call, 0, sizeof(*call));

	switch (number) {
		case 1:		return LINUX_exit;
		case 2:		return LINUX_fork;
		case 3:		return LINUX_read;
		case 4:		return LINUX_write;
		case 5:		return LINUX_open;
		case 6:		return LINUX_close;
		case 7:		// waitpid(pid, status, options)
			SX(0);
			args[3] = 0;
			return LINUX_wait4;
		case 8:		return LINUX_creat;
		case 9:		return LINUX_link;
		case 10:	return LINUX_unlink;
		case 11:	KIND(RENGUIN_I386_EXECVE); return LINUX_execve;
		case 12:	return LINUX_chdir;
		case 13:	KIND(RENGUIN_I386_TIME); return LINUX_time;
		case 14:	return LINUX_mknod;
		case 15:	return LINUX_chmod;
		case 19:	SX(1); return LINUX_lseek;
		case 20:	return LINUX_getpid;
		case 21:	return LINUX_mount;
		case 22:	args[1] = 0; return LINUX_umount2;	// oldumount
		case 27:	return LINUX_alarm;
		case 29:	return LINUX_pause;
		case 30:	KIND(RENGUIN_I386_UTIME); return LINUX_utime;
		case 33:	return LINUX_access;
		case 36:	return LINUX_sync;
		case 37:	SX(0); SX(1); return LINUX_kill;
		case 38:	return LINUX_rename;
		case 39:	return LINUX_mkdir;
		case 40:	return LINUX_rmdir;
		case 41:	return LINUX_dup;
		case 42:	return LINUX_pipe;
		case 43:	KIND(RENGUIN_I386_TIMES); return LINUX_times;
		case 45:	return LINUX_brk;
		case 54:	return LINUX_ioctl;
		case 55:	KIND(RENGUIN_I386_FCNTL); return LINUX_fcntl;
		case 57:	SX(0); SX(1); return LINUX_setpgid;
		case 60:	return LINUX_umask;
		case 61:	return LINUX_chroot;
		case 63:	return LINUX_dup2;
		case 64:	return LINUX_getppid;
		case 65:	return LINUX_getpgrp;
		case 66:	return LINUX_setsid;
		case 67:	// sigaction(signal, new, old): rt_sigaction with old
			KIND(RENGUIN_I386_SIGACTION);	// layouts
			return LINUX_rt_sigaction;
		case 72:	// sigsuspend(mask)
			KIND(RENGUIN_I386_SIGSUSPEND);
			return LINUX_rt_sigsuspend;
		case 73:	KIND(RENGUIN_I386_SIGPENDING); return LINUX_rt_sigpending;
		case 74:	return LINUX_sethostname;
		case 75:	KIND(RENGUIN_I386_SETRLIMIT); return LINUX_setrlimit;
		case 76:	// old getrlimit, ugetrlimit (191): prlimit64(0, ...)
		case 191:
			KIND(number == 76 ? RENGUIN_I386_OLD_GETRLIMIT
				: RENGUIN_I386_GETRLIMIT);
			args[3] = args[1];
			args[1] = args[0];
			args[0] = 0;
			args[2] = 0;
			return LINUX_prlimit64;
		case 77:	SX(0); KIND(RENGUIN_I386_RUSAGE1); return LINUX_getrusage;
		case 78:	KIND(RENGUIN_I386_GETTIMEOFDAY); return LINUX_gettimeofday;
		case 82:	// old select: a struct of the five arguments
		{
			uint32 values[5];
			if (renguin_copy_in(values, args[0], sizeof(values)) != B_OK)
				return -LX_EFAULT;
			for (int i = 0; i < 5; i++)
				args[i] = values[i];
			SX(0);
			KIND(RENGUIN_I386_SELECT);
			return LINUX_select;
		}
		case 83:	return LINUX_symlink;
		case 85:	return LINUX_readlink;
		case 90:	// old mmap: a struct of the six arguments
		{
			uint32 values[6];
			if (renguin_copy_in(values, args[0], sizeof(values)) != B_OK)
				return -LX_EFAULT;
			if ((values[5] & (B_PAGE_SIZE - 1)) != 0)
				return -LX_EINVAL;
			for (int i = 0; i < 6; i++)
				args[i] = values[i];
			SX(4);
			return LINUX_mmap;
		}
		case 91:	return LINUX_munmap;
		case 92:	SX(1); return LINUX_truncate;
		case 93:	SX(1); return LINUX_ftruncate;
		case 94:	return LINUX_fchmod;
		case 95:	return LINUX_fchown;
		case 96:	SX(1); return LINUX_getpriority;
		case 97:	SX(1); SX(2); return LINUX_setpriority;
		case 99:	KIND(RENGUIN_I386_STATFS); return LINUX_statfs;
		case 100:	KIND(RENGUIN_I386_STATFS); return LINUX_fstatfs;
		case 102:	// socketcall(call, uint32 args[])
		{
			// the sub-call's number among the direct calls (359-373,
			// 337, 345) and its argument count
			static const int16 kDirect[21] = { 0, 359, 361, 362, 363,
				364, 367, 368, 360, 369, 371, 369, 371, 373, 366, 365,
				370, 372, 364, 337, 345 };
			static const uint8 kCount[21] = { 0, 3, 3, 3, 2, 3, 3, 3, 4,
				4, 4, 6, 6, 2, 5, 5, 3, 3, 4, 5, 4 };
			uint32 subCall = (uint32)args[0];
			if (subCall < 1 || subCall > 20)
				return -LX_EINVAL;
			uint32 values[6] = {};
			if (renguin_copy_in(values, args[1],
					kCount[subCall] * sizeof(uint32)) != B_OK) {
				return -LX_EFAULT;
			}
			for (int i = 0; i < 6; i++)
				args[i] = values[i];
			if (subCall == 5)		// accept: accept4 without flags
				args[3] = 0;
			if (subCall == 9 || subCall == 10) {
				// send, recv: sendto, recvfrom without an address
				args[4] = 0;
				args[5] = 0;
			}
			return renguin_i386_translate(kDirect[subCall], args, call);
		}
		case 104:	KIND(RENGUIN_I386_SETITIMER); return LINUX_setitimer;
		case 105:	KIND(RENGUIN_I386_GETITIMER); return LINUX_getitimer;
		case 106:	KIND(RENGUIN_I386_OLDSTAT); return LINUX_stat;
		case 107:	KIND(RENGUIN_I386_OLDSTAT); return LINUX_lstat;
		case 108:	KIND(RENGUIN_I386_OLDSTAT); return LINUX_fstat;
		case 114:	SX(0); KIND(RENGUIN_I386_WAIT4); return LINUX_wait4;
		case 116:	KIND(RENGUIN_I386_SYSINFO); return LINUX_sysinfo;
		case 117:	// ipc(call, first, second, third, ptr, fifth)
		{
			uint32 version = (uint32)args[0] >> 16;
			uint32 subCall = (uint32)args[0] & 0xffff;
			uint64 first = args[1], second = args[2], third = args[3];
			uint64 ptr = args[4], fifth = args[5];
			memset(args, 0, 6 * sizeof(uint64));
			args[0] = first;
			switch (subCall) {
				case 1:		// semop(id, ops, count)
				case 4:		// semtimedop(id, ops, count, timeout)
					args[1] = ptr;
					args[2] = second;
					args[3] = subCall == 4 ? fifth : 0;
					KIND(RENGUIN_I386_SEMTIMEDOP);
					return LINUX_semtimedop;
				case 2:		// semget(key, count, flags)
					args[1] = second;
					args[2] = third;
					return LINUX_semget;
				case 3:		// semctl(id, number, command, union*)
				{
					uint32 value;
					if (ptr == 0)
						return -LX_EINVAL;
					if (renguin_copy_in(&value, ptr, sizeof(value)) != B_OK)
						return -LX_EFAULT;
					args[1] = second;
					args[2] = third;
					args[3] = value;
					KIND(RENGUIN_I386_SEMCTL);
					return LINUX_semctl;
				}
				case 11:	// msgsnd(id, message, size, flags)
					args[1] = ptr;
					args[2] = second;
					args[3] = third;
					KIND(RENGUIN_I386_MSGSND);
					return LINUX_msgsnd;
				case 12:	// msgrcv
				{
					if (version == 0) {
						// ptr: struct ipc_kludge { msgp, msgtyp }
						uint32 kludge[2];
						if (ptr == 0)
							return -LX_EINVAL;
						if (renguin_copy_in(kludge, ptr, sizeof(kludge))
								!= B_OK)
							return -LX_EFAULT;
						args[1] = kludge[0];
						args[3] = kludge[1];
					} else {
						args[1] = ptr;
						args[3] = fifth;
					}
					args[2] = second;
					args[4] = third;
					KIND(RENGUIN_I386_MSGRCV);
					return LINUX_msgrcv;
				}
				case 13:	// msgget(key, flags)
					args[1] = second;
					return LINUX_msgget;
				case 14:	// msgctl(id, command, buffer)
					args[1] = second;
					args[2] = ptr;
					KIND(RENGUIN_I386_MSGCTL);
					return LINUX_msgctl;
				case 21:	// shmat(id, address, flags), result in *third
					if (version == 1)
						return -LX_EINVAL;	// iBCS2 only
					args[1] = ptr;
					args[2] = second;
					args[3] = third;
					KIND(RENGUIN_I386_SHMAT_IPC);
					return LINUX_shmat;
				case 22:	// shmdt(address)
					args[0] = ptr;
					return LINUX_shmdt;
				case 23:	// shmget(key, size, flags)
					args[1] = second;
					args[2] = third;
					return LINUX_shmget;
				case 24:	// shmctl(id, command, buffer)
					args[1] = second;
					args[2] = ptr;
					KIND(RENGUIN_I386_SHMCTL);
					return LINUX_shmctl;
			}
			return -LX_EINVAL;
		}
		case 118:	return LINUX_fsync;
		case 119:	KIND(RENGUIN_I386_SIGRETURN); return LINUX_rt_sigreturn;
		case 120:	// clone(flags, stack, parent_tid, tls, child_tid)
		{
			// PR 4: CLONE_SETTLS's tls is a struct user_desc*, which
			// renguin_create_thread() reads for an i386 team
			uint64 tls = args[3];
			args[3] = args[4];
			args[4] = tls;
			return LINUX_clone;
		}
		case 121:	return LINUX_setdomainname;
		case 122:	return LINUX_uname;
		case 123:	KIND(RENGUIN_I386_MODIFY_LDT); return LINUX_modify_ldt;
		case 125:	return LINUX_mprotect;
		case 126:	KIND(RENGUIN_I386_SIGPROCMASK); return LINUX_rt_sigprocmask;
		case 132:	SX(0); return LINUX_getpgid;
		case 133:	return LINUX_fchdir;
		case 136:	return LINUX_personality;
		case 138:	return LINUX_setfsuid;
		case 139:	return LINUX_setfsgid;
		case 140:	// _llseek(fd, high, low, loff_t* result, whence)
		{
			int64 offset = (int64)JOIN(2, 1);
			uint64 result = args[3];
			int whence = (int)args[4];
			args[1] = offset;
			args[2] = whence;
			call->user[0] = result;
			KIND(RENGUIN_I386_LLSEEK);
			return LINUX_lseek;
		}
		case 141:	KIND(RENGUIN_I386_GETDENTS); return LINUX_getdents64;
		case 142:	SX(0); KIND(RENGUIN_I386_SELECT); return LINUX_select;
		case 143:	return LINUX_flock;
		case 144:	return LINUX_msync;
		case 145:	KIND(RENGUIN_I386_IOVEC); return LINUX_readv;
		case 146:	KIND(RENGUIN_I386_IOVEC); return LINUX_writev;
		case 147:	SX(0); return LINUX_getsid;
		case 148:	return LINUX_fdatasync;
		case 150:	return LINUX_mlock;
		case 151:	return LINUX_munlock;
		case 152:	return LINUX_mlockall;
		case 153:	return LINUX_munlockall;
		case 154:	SX(0); return LINUX_sched_setparam;
		case 155:	SX(0); return LINUX_sched_getparam;
		case 156:	SX(0); return LINUX_sched_setscheduler;
		case 157:	SX(0); return LINUX_sched_getscheduler;
		case 158:	return LINUX_sched_yield;
		case 159:	return LINUX_sched_get_priority_max;
		case 160:	return LINUX_sched_get_priority_min;
		case 161:
			SX(0);
			KIND(RENGUIN_I386_TIMESPEC_OUT1);
			return LINUX_sched_rr_get_interval;
		case 162:	KIND(RENGUIN_I386_NANOSLEEP); return LINUX_nanosleep;
		case 163:	return LINUX_mremap;
		case 168:	SX(2); return LINUX_poll;
		case 172:	KIND(RENGUIN_I386_PRCTL); return LINUX_prctl;
		case 173:	KIND(RENGUIN_I386_RT_SIGRETURN); return LINUX_rt_sigreturn;
		case 174:	KIND(RENGUIN_I386_RT_SIGACTION); return LINUX_rt_sigaction;
		case 175:	return LINUX_rt_sigprocmask;
		case 176:	return LINUX_rt_sigpending;
		case 177:
			KIND(RENGUIN_I386_SIGTIMEDWAIT);
			return LINUX_rt_sigtimedwait;
		case 178:
			SX(0);
			KIND(RENGUIN_I386_SIGQUEUEINFO);
			return LINUX_rt_sigqueueinfo;
		case 179:	return LINUX_rt_sigsuspend;
		case 180:	// pread64(fd, buffer, count, low, high)
		case 181:
			args[3] = JOIN(3, 4);
			args[4] = 0;
			return number == 180 ? LINUX_pread64 : LINUX_pwrite64;
		case 183:	return LINUX_getcwd;
		case 184:	return LINUX_capget;
		case 185:	return LINUX_capset;
		case 186:	KIND(RENGUIN_I386_SIGALTSTACK); return LINUX_sigaltstack;
		case 187:	KIND(RENGUIN_I386_SENDFILE); return LINUX_sendfile;
		case 190:	return LINUX_vfork;
		case 192:
			// mmap2: the offset in 4096-byte units; fd and offset as the
			// i386 program passed them (an fd of -1 is 0xffffffff here,
			// which the handler reads as int)
			args[5] = args[5] * 4096;
			return LINUX_mmap;
		case 193:	// truncate64(path, low, high)
		case 194:
			args[1] = JOIN(1, 2);
			args[2] = 0;
			return number == 193 ? LINUX_truncate : LINUX_ftruncate;
		case 195:	KIND(RENGUIN_I386_STAT64); return LINUX_stat;
		case 196:	KIND(RENGUIN_I386_STAT64); return LINUX_lstat;
		case 197:	KIND(RENGUIN_I386_STAT64); return LINUX_fstat;
		case 198:	return LINUX_lchown;
		case 199:	return LINUX_getuid;
		case 200:	return LINUX_getgid;
		case 201:	return LINUX_geteuid;
		case 202:	return LINUX_getegid;
		case 203:	return LINUX_setreuid;
		case 204:	return LINUX_setregid;
		case 205:	SX(0); return LINUX_getgroups;
		case 206:	SX(0); return LINUX_setgroups;
		case 207:	return LINUX_fchown;
		case 208:	return LINUX_setresuid;
		case 209:	return LINUX_getresuid;
		case 210:	return LINUX_setresgid;
		case 211:	return LINUX_getresgid;
		case 212:	return LINUX_chown;
		case 213:	return LINUX_setuid;
		case 214:	return LINUX_setgid;
		case 215:	return LINUX_setfsuid;
		case 216:	return LINUX_setfsgid;
		case 217:	return LINUX_pivot_root;
		case 218:	return LINUX_mincore;
		case 219:	return LINUX_madvise;
		case 220:	KIND(RENGUIN_I386_GETDENTS64); return LINUX_getdents64;
		case 221:	KIND(RENGUIN_I386_FCNTL64); return LINUX_fcntl;
		case 224:	return LINUX_gettid;
		case 225:	// readahead(fd, low, high, count)
			args[1] = JOIN(1, 2);
			args[2] = args[3];
			args[3] = 0;
			return LINUX_readahead;
		case 226:	return LINUX_setxattr;
		case 227:	return LINUX_lsetxattr;
		case 228:	return LINUX_fsetxattr;
		case 229:	return LINUX_getxattr;
		case 230:	return LINUX_lgetxattr;
		case 231:	return LINUX_fgetxattr;
		case 232:	return LINUX_listxattr;
		case 233:	return LINUX_llistxattr;
		case 234:	return LINUX_flistxattr;
		case 235:	return LINUX_removexattr;
		case 236:	return LINUX_lremovexattr;
		case 237:	return LINUX_fremovexattr;
		case 238:	SX(0); return LINUX_tkill;
		case 239:	return LINUX_sendfile;	// sendfile64: a loff_t*
		case 240:	KIND(RENGUIN_I386_FUTEX); return LINUX_futex;
		case 241:	SX(0); return LINUX_sched_setaffinity;
		case 242:	SX(0); return LINUX_sched_getaffinity;
		case 243:	// set_thread_area, get_thread_area (ia32_tls.cpp)
			KIND(RENGUIN_I386_SET_THREAD_AREA);
			return LINUX_set_thread_area;
		case 244:
			KIND(RENGUIN_I386_GET_THREAD_AREA);
			return LINUX_get_thread_area;
		case 250:	// fadvise64(fd, low, high, size_t length, advice)
			args[1] = JOIN(1, 2);
			args[2] = (uint32)args[3];
			args[3] = args[4];
			args[4] = 0;
			return LINUX_fadvise64;
		case 252:	return LINUX_exit_group;
		case 254:	return LINUX_epoll_create;
		case 255:	return LINUX_epoll_ctl;		// epoll_event: packed
		case 256:	SX(2); return LINUX_epoll_wait;	// on both
		case 258:	return LINUX_set_tid_address;
		case 259:	SX(0); KIND(RENGUIN_I386_TIMER_CREATE); return LINUX_timer_create;
		case 260:	KIND(RENGUIN_I386_TIMER_SETTIME); return LINUX_timer_settime;
		case 261:	KIND(RENGUIN_I386_TIMER_GETTIME); return LINUX_timer_gettime;
		case 262:	return LINUX_timer_getoverrun;
		case 263:	return LINUX_timer_delete;
		case 265:	SX(0); KIND(RENGUIN_I386_TIMESPEC_OUT1); return LINUX_clock_gettime;
		case 266:	SX(0); KIND(RENGUIN_I386_TIMESPEC_OUT1); return LINUX_clock_getres;
		case 267:
			SX(0);
			KIND(RENGUIN_I386_CLOCK_NANOSLEEP);
			return LINUX_clock_nanosleep;
		case 268:	// statfs64(path, size, buffer)
		case 269:
			if ((uint32)args[1] != 84)	// sizeof(struct statfs64), i386
				return -LX_EINVAL;
			args[1] = args[2];
			args[2] = 0;
			KIND(RENGUIN_I386_STATFS64);
			return number == 268 ? LINUX_statfs : LINUX_fstatfs;
		case 270:	SX(0); SX(1); return LINUX_tgkill;
		case 271:	KIND(RENGUIN_I386_UTIMES); return LINUX_utimes;
		case 272:	// fadvise64_64(fd, low, high, length low, high, advice)
			args[1] = JOIN(1, 2);
			args[2] = JOIN(3, 4);
			args[3] = args[5];
			args[4] = args[5] = 0;
			return LINUX_fadvise64;
		case 284:	SX(1); KIND(RENGUIN_I386_WAITID); return LINUX_waitid;
		case 291:	return LINUX_inotify_init;
		case 292:	return LINUX_inotify_add_watch;
		case 293:	return LINUX_inotify_rm_watch;
		case 295:	return LINUX_openat;
		case 296:	return LINUX_mkdirat;
		case 297:	return LINUX_mknodat;
		case 298:	return LINUX_fchownat;
		case 299:	KIND(RENGUIN_I386_FUTIMESAT); return LINUX_futimesat;
		case 300:	KIND(RENGUIN_I386_FSTATAT64); return LINUX_newfstatat;
		case 301:	return LINUX_unlinkat;
		case 302:	return LINUX_renameat;
		case 303:	return LINUX_linkat;
		case 304:	return LINUX_symlinkat;
		case 305:	return LINUX_readlinkat;
		case 306:	return LINUX_fchmodat;
		case 307:	return LINUX_faccessat;
		case 308:	SX(0); KIND(RENGUIN_I386_PSELECT6); return LINUX_pselect6;
		case 309:	KIND(RENGUIN_I386_PPOLL); return LINUX_ppoll;
		case 310:	return LINUX_unshare;
		// R16 PR 1: the compat robust list (threads.cpp reads the ABI of
		// the call: a 12-byte head, 32-bit values out)
		case 311:	return LINUX_set_robust_list;
		case 312:	SX(0); return LINUX_get_robust_list;
		case 314:	// sync_file_range(fd, low, high, low, high, flags)
			args[1] = JOIN(1, 2);
			args[2] = JOIN(3, 4);
			args[3] = args[5];
			args[4] = args[5] = 0;
			return LINUX_sync_file_range;
		case 318:	return LINUX_getcpu;
		case 319:	SX(2); return LINUX_epoll_pwait;
		case 320:	KIND(RENGUIN_I386_UTIMENSAT); return LINUX_utimensat;
		case 321:	return LINUX_signalfd;
		case 322:	SX(0); return LINUX_timerfd_create;
		case 323:	return LINUX_eventfd;
		case 324:	// fallocate(fd, mode, offset low, high, length low, high)
			args[2] = JOIN(2, 3);
			args[3] = JOIN(4, 5);
			args[4] = args[5] = 0;
			return LINUX_fallocate;
		case 325:	KIND(RENGUIN_I386_TIMER_SETTIME); return LINUX_timerfd_settime;
		case 326:	KIND(RENGUIN_I386_TIMER_GETTIME); return LINUX_timerfd_gettime;
		case 327:	return LINUX_signalfd4;
		case 328:	return LINUX_eventfd2;
		case 329:	return LINUX_epoll_create1;
		case 330:	return LINUX_dup3;
		case 331:	return LINUX_pipe2;
		case 332:	return LINUX_inotify_init1;
		case 333:	// preadv(fd, iov, count, low, high)
		case 334:
			args[3] = JOIN(3, 4);
			args[4] = 0;
			KIND(RENGUIN_I386_IOVEC);
			return number == 333 ? LINUX_preadv : LINUX_pwritev;
		case 335:
			SX(0); SX(1);
			KIND(RENGUIN_I386_TGSIGQUEUEINFO);
			return LINUX_rt_tgsigqueueinfo;
		case 337:	KIND(RENGUIN_I386_RECVMMSG); return LINUX_recvmmsg;
		case 340:	SX(0); return LINUX_prlimit64;
		case 341:	return LINUX_name_to_handle_at;
		case 342:	return LINUX_open_by_handle_at;
		case 344:	return LINUX_syncfs;
		case 345:	KIND(RENGUIN_I386_SENDMMSG); return LINUX_sendmmsg;
		case 346:	return LINUX_setns;
		case 353:	return LINUX_renameat2;
		case 354:	KIND(RENGUIN_I386_SECCOMP); return LINUX_seccomp;
		case 355:	return LINUX_getrandom;
		case 356:	return LINUX_memfd_create;
		case 359:	return LINUX_socket;
		case 360:	return LINUX_socketpair;
		case 361:	return LINUX_bind;
		case 362:	return LINUX_connect;
		case 363:	return LINUX_listen;
		case 364:	return LINUX_accept4;
		case 365:	KIND(RENGUIN_I386_GETSOCKOPT); return LINUX_getsockopt;
		case 366:	KIND(RENGUIN_I386_SETSOCKOPT); return LINUX_setsockopt;
		case 367:	return LINUX_getsockname;
		case 368:	return LINUX_getpeername;
		case 369:	return LINUX_sendto;
		case 370:	KIND(RENGUIN_I386_SENDMSG); return LINUX_sendmsg;
		case 371:	return LINUX_recvfrom;
		case 372:	KIND(RENGUIN_I386_RECVMSG); return LINUX_recvmsg;
		case 373:	return LINUX_shutdown;
		case 375:	return LINUX_membarrier;
		case 376:	return LINUX_mlock2;
		case 377:	return LINUX_copy_file_range;
		case 378:	// preadv2(fd, iov, count, low, high, flags)
		case 379:
			args[3] = JOIN(3, 4);
			args[4] = 0;
			KIND(RENGUIN_I386_IOVEC);
			return number == 378 ? LINUX_preadv2 : LINUX_pwritev2;
		case 383:	KIND(RENGUIN_I386_STATX); return LINUX_statx;
		case 386:	return LINUX_rseq;
		case 393:	return LINUX_semget;
		case 394:	KIND(RENGUIN_I386_SEMCTL); return LINUX_semctl;
		case 395:	return LINUX_shmget;
		case 396:	KIND(RENGUIN_I386_SHMCTL); return LINUX_shmctl;
		case 397:	KIND(RENGUIN_I386_SHMAT); return LINUX_shmat;
		case 398:	return LINUX_shmdt;
		case 399:	return LINUX_msgget;
		case 400:	KIND(RENGUIN_I386_MSGSND); return LINUX_msgsnd;
		case 401:	KIND(RENGUIN_I386_MSGRCV); return LINUX_msgrcv;
		case 402:	KIND(RENGUIN_I386_MSGCTL); return LINUX_msgctl;
		// the *_time64 calls take the x86-64 layouts
		case 403:	SX(0); return LINUX_clock_gettime;
		case 406:	SX(0); return LINUX_clock_getres;
		case 407:	SX(0); return LINUX_clock_nanosleep;
		case 408:	return LINUX_timer_gettime;
		case 409:	return LINUX_timer_settime;
		case 410:	return LINUX_timerfd_gettime;
		case 411:	return LINUX_timerfd_settime;
		case 412:	return LINUX_utimensat;
		case 413:
			SX(0);
			KIND(RENGUIN_I386_PSELECT6_64);
			return LINUX_pselect6;
		case 414:	return LINUX_ppoll;
		case 417:	KIND(RENGUIN_I386_RECVMMSG64); return LINUX_recvmmsg;
		case 420:	return LINUX_semtimedop;
		case 421:
			KIND(RENGUIN_I386_SIGTIMEDWAIT64);
			return LINUX_rt_sigtimedwait;
		case 422:	return LINUX_futex;
		case 423:	SX(0); return LINUX_sched_rr_get_interval;
		case 424:	// pidfd_send_signal(fd, signal, info, flags)
			if (args[2] != 0)
				KIND(RENGUIN_I386_SIGQUEUEINFO);
			return LINUX_pidfd_send_signal;
		case 434:	return LINUX_pidfd_open;
		case 435:	KIND(RENGUIN_I386_CLONE3); return LINUX_clone3;
		case 436:	return LINUX_close_range;
		case 437:	return LINUX_openat2;
		case 438:	return LINUX_pidfd_getfd;
		case 439:	return LINUX_faccessat2;
		case 441:	return LINUX_epoll_pwait2;
		case 449:	return LINUX_futex_waitv;	// same layout on both ABIs
		case 452:	return LINUX_fchmodat2;
	}
	return -LX_ENOSYS;
	#undef SX
	#undef JOIN
	#undef KIND
}


static void syscall_entry(struct iframe* frame, bool i386);


void
renguin_syscall(struct iframe* frame)
{
	renguin_thread* data
		= (renguin_thread*)thread_get_current_thread()->personality_data;
	if (data != NULL) {
		data->i386_call = false;
		data->compat_nested_ok = false;
		data->compat_scratch_used = 0;
	}
	syscall_entry(frame, false);
}


/*!	R13b: `int $0x80` (foreign_personality.h, syscall32). An i386 call
	only for a team whose program is an i386 image (renguin_team::ia32,
	set at exec from the ELF class) running in the 32-bit user code
	segment; a 64-bit program's `int $0x80`, from either segment and
	whatever its personality(), stays the fault it was (security model
	section 7: refused, Linux runs the i386 table there).
*/
bool
renguin_syscall32(struct iframe* frame)
{
	Thread* thread = thread_get_current_thread();
	renguin_team* teamData = (renguin_team*)thread->team->personality_data;
	if (teamData == NULL || !teamData->ia32
		|| frame->cs != USER32_CODE_SELECTOR) {
		return false;
	}
	// the instruction itself: `cd 80` (no prefix)
	uint8 code[2];
	if (user_memcpy(code, (void*)frame->ip, sizeof(code)) != B_OK
		|| code[0] != 0xcd || code[1] != 0x80) {
		return false;
	}
	frame->ip += 2;
	// the call number is eax, as Linux's do_int80_syscall_32() reads it
	frame->orig_rax = (uint32)frame->ax;
	// review of #130, note 1: the entry ABI is recorded on the thread;
	// without data of its own to record it in, the call does not run
	renguin_thread* data = renguin_current_thread_data(true);
	if (data == NULL) {
		frame->ax = (uint64)-LX_ENOMEM;
		return true;
	}
	data->i386_call = true;
	data->compat_nested_ok = false;
	data->compat_scratch_used = 0;
	syscall_entry(frame, true);
	return true;
}


static void
syscall_entry(struct iframe* frame, bool i386)
{
	// batch 17 (R1a): the call number is (int)orig_rax, the low 32 bits,
	// as Linux's do_syscall_64(struct pt_regs*, int nr) reads it (6.1,
	// the version Renguin reports; security model section 3.4):
	// 0x100000027 is getpid. Dispatch, the seccomp check and the filters
	// (R1b) all use this one value.
	// Numbers outside the table (negative ones, x32's 0x40000000 bit)
	// fall to the default case: ENOSYS, as on a kernel without x32.
	Thread* thread = thread_get_current_thread();
	renguin_thread* threadData = (renguin_thread*)thread->personality_data;

	// R7: the syscall-enter-stop of a thread its tracer resumed with
	// PTRACE_SYSCALL comes first, as Linux's syscall_trace_enter(): the
	// tracer may change the call (orig_rax, the arguments) or skip it
	// (orig_rax -1; rax is then the result). The exit stop follows.
	if (!renguin_ptrace_syscall_entry(frame)) {
		renguin_ptrace_syscall_exit(frame);
		return;
	}
	int number = (int)frame->orig_rax;

	// Rule 2.2 of the security model: the seccomp check comes before any
	// argument is read and before a handler is chosen (after R7's ptrace
	// syscall-enter-stop, as on Linux). With no seccomp mode this
	// is a load and a branch; a thread without data of its own has its
	// team's initial confinement (seccomp.cpp). The mode is read with
	// acquire ordering, the filter chain after it (section 3.6; a plain
	// load on x86).
	{
		uint8 mode;
		if (threadData != NULL) {
			mode = __atomic_load_n(&threadData->confinement.seccomp_mode,
				__ATOMIC_ACQUIRE);
		} else {
			renguin_team* teamData
				= (renguin_team*)thread->team->personality_data;
			// No team data: a state Renguin cannot represent, so the
			// call does not run (fail closed, rule 2.1).
			// TSYNC (R1c) may set the initial one too.
			mode = teamData != NULL
				? __atomic_load_n(&teamData->initial_confinement.seccomp_mode,
					__ATOMIC_ACQUIRE)
				: RENGUIN_SECCOMP_MODE_DEAD;
		}
		// When the call does not run, the check has set rax (an errno,
		// or the number for TRAP) or is ending the thread.
		if (mode != RENGUIN_SECCOMP_MODE_DISABLED
			&& !renguin_seccomp_check(thread, frame, number, mode)) {
			renguin_ptrace_syscall_exit(frame);
			return;
		}
		// R7: SECCOMP_RET_TRACE's tracer may have changed the call
		number = (int)frame->orig_rax;
	}

	// R6: a clone(CLONE_FS) relative changed the shared root, working
	// directory or umask since this team last looked (fsshare.cpp; a load
	// and a branch otherwise)
	{
		renguin_team* teamData
			= (renguin_team*)thread->team->personality_data;
		if (teamData != NULL && teamData->fs_share != NULL
			&& renguin_fs_share_apply(teamData) != B_OK) {
			// review of PR #109, finding 3: the team is being killed;
			// the call that brought the change does not run
			frame->ax = (uint64)-LX_EINTR;
			renguin_ptrace_syscall_exit(frame);
			return;
		}
	}

	uint64 args[6];
	renguin_frame_syscall_args(threadData, frame, args);
	renguin_i386_call i386Call;
	i386Call.kind = RENGUIN_I386_NONE;
	if (i386) {
		// R13b: after the seccomp check and ptrace, which saw the i386
		// number and arguments; from here the x86-64 call that does the
		// same (PR 3: with the i386 structures converted below)
		int x86Number = renguin_i386_translate(number, args, &i386Call);
		if (x86Number < 0) {
			frame->ax = (uint64)(int64)x86Number;
			renguin_ptrace_syscall_exit(frame);
			return;
		}
		number = x86Number;
	}
	uint64 a1 = args[0], a2 = args[1], a3 = args[2];
	uint64 a4 = args[3], a5 = args[4], a6 = args[5];
	int64 result;

	TRACE("team %" B_PRId32 " call %d\n", thread->team->id, number);

	// Restart state belongs to one call. Haiku never clears "always
	// restart" once a call (sigwait) has set it, and the policy may be left
	// from a call that was restarted without a handler running.
	if ((thread->flags & THREAD_FLAGS_ALWAYS_RESTART_SYSCALL) != 0)
		atomic_and(&thread->flags, ~THREAD_FLAGS_ALWAYS_RESTART_SYSCALL);
	if (threadData != NULL)
		threadData->restart_policy = RENGUIN_RESTART_SYS;

	trace_call((uint32)number, a1, a2, a3, 0, true);

	// R4: inside a PID namespace, the pids these calls take are the
	// namespace's numbers (security model section 4.4); one with no host
	// team is ESRCH before the handler runs. The seccomp filters above saw
	// the numbers as given, as Linux's do.
	const bool pidNamespace = renguin_pidns_active();
	int64 pidError = pidNamespace ? translate_pid_arguments(number, &a1, &a2)
		: 0;
	// fix/scratch-window-hardening: no argument names the kernel-only
	// window. PR #102 review, finding 1: the window is reserved before the
	// arguments are looked at, so that the program's first call that needs
	// scratch space cannot aim a pointer at the window it makes (a load and
	// a branch once the window exists)
	if (thread->team->kernel_only_base == 0)
		renguin_scratch_window_ensure();
	if (thread->team->kernel_only_base != 0) {
		uint64 arguments[6] = { a1, a2, a3, a4, a5, a6 };
		replace_window_arguments(number, arguments);
		a1 = arguments[0]; a2 = arguments[1]; a3 = arguments[2];
		a4 = arguments[3]; a5 = arguments[4]; a6 = arguments[5];
	}

	// R13b PR 3: an i386 call's structures, converted for the x86-64
	// handler after the arguments were checked above (ia32.cpp); a
	// conversion that fails, or a call it handles itself, gives the result
	bool converted = false;
	bool convertedResult = false;
	if (pidError == 0 && i386Call.kind != RENGUIN_I386_NONE) {
		uint64 arguments[6] = { a1, a2, a3, a4, a5, a6 };
		converted = renguin_i386_prepare(&i386Call, arguments, &result);
		if (converted) {
			a1 = arguments[0]; a2 = arguments[1]; a3 = arguments[2];
			a4 = arguments[3]; a5 = arguments[4]; a6 = arguments[5];
			threadData->compat_nested_ok = i386Call.nested_ok;
		} else
			convertedResult = true;
	}

	if (convertedResult) {
		// the conversion gave the result (an error, or a call it handles
		// itself: execve, sigreturn)
	} else if (pidError != 0)
		result = pidError;
	else switch (number) {
		// --- I/O (file.cpp) ---
		case LINUX_read:
			result = renguin_sys_read((int)a1, a2, a3);
			break;
		case LINUX_write:
			result = renguin_sys_write((int)a1, a2, a3);
			break;
		case LINUX_pread64:
			result = renguin_sys_pread64((int)a1, a2, a3, (int64)a4);
			break;
		case LINUX_pwrite64:
			result = renguin_sys_pwrite64((int)a1, a2, a3, (int64)a4);
			break;
		case LINUX_readv:
			result = renguin_sys_readv((int)a1, a2, a3);
			break;
		case LINUX_writev:
			result = renguin_sys_writev((int)a1, a2, a3);
			break;
		// x86-64 passes the offset whole in the fourth argument (the
		// fifth, its high half, is for 32-bit ABIs).
		case LINUX_preadv:
			result = renguin_sys_preadv((int)a1, a2, a3, (int64)a4, 0, false,
				false);
			break;
		case LINUX_pwritev:
			result = renguin_sys_preadv((int)a1, a2, a3, (int64)a4, 0, true,
				false);
			break;
		case LINUX_preadv2:
			result = renguin_sys_preadv((int)a1, a2, a3, (int64)a4, a6, false,
				true);
			break;
		case LINUX_pwritev2:
			result = renguin_sys_preadv((int)a1, a2, a3, (int64)a4, a6, true,
				true);
			break;
		case LINUX_lseek:
			result = renguin_sys_lseek((int)a1, (int64)a2, (int)a3);
			break;
		case LINUX_ioctl:
			result = renguin_sys_ioctl((int)a1, a2, a3);
			break;
		case LINUX_fsync:
		case LINUX_fdatasync:
			result = renguin_sys_fsync((int)a1);
			break;
		case LINUX_ftruncate:
			result = renguin_sys_ftruncate((int)a1, (int64)a2);
			break;

		// --- Opening, stat, paths (file.cpp) ---
		case LINUX_open:
			result = renguin_sys_openat(LX_AT_FDCWD, a1, a2, a3);
			break;
		case LINUX_openat:
			result = renguin_sys_openat((int)a1, a2, a3, a4);
			break;
		case LINUX_close:
			result = renguin_sys_close((int)a1);
			break;
		case LINUX_stat:
			result = renguin_sys_newfstatat(LX_AT_FDCWD, a1, a2, 0);
			break;
		case LINUX_lstat:
			result = renguin_sys_newfstatat(LX_AT_FDCWD, a1, a2,
				LX_AT_SYMLINK_NOFOLLOW);
			break;
		case LINUX_fstat:
			result = renguin_sys_fstat((int)a1, a2);
			break;
		case LINUX_newfstatat:
			result = renguin_sys_newfstatat((int)a1, a2, a3, a4);
			break;
		case LINUX_readlink:
			result = renguin_sys_readlinkat(LX_AT_FDCWD, a1, a2, a3);
			break;
		case LINUX_readlinkat:
			result = renguin_sys_readlinkat((int)a1, a2, a3, a4);
			break;
		case LINUX_access:
			result = renguin_sys_faccessat(LX_AT_FDCWD, a1, a2, 0);
			break;
		case LINUX_faccessat:
			result = renguin_sys_faccessat((int)a1, a2, a3, 0);
			break;
		case LINUX_faccessat2:
			result = renguin_sys_faccessat((int)a1, a2, a3, a4);
			break;
		case LINUX_getdents64:
			result = renguin_sys_getdents64((int)a1, a2, a3);
			break;
		case LINUX_getcwd:
			result = renguin_sys_getcwd(a1, a2);
			break;
		case LINUX_chdir:
			result = renguin_sys_chdir(a1);
			break;
		case LINUX_fchdir:
			result = renguin_sys_fchdir((int)a1);
			break;
		case LINUX_mkdir:
			result = renguin_sys_mkdirat(LX_AT_FDCWD, a1, a2);
			break;
		case LINUX_mkdirat:
			result = renguin_sys_mkdirat((int)a1, a2, a3);
			break;
		case LINUX_unlink:
			result = renguin_sys_unlinkat(LX_AT_FDCWD, a1, 0);
			break;
		case LINUX_rmdir:
			result = renguin_sys_unlinkat(LX_AT_FDCWD, a1, LX_AT_REMOVEDIR);
			break;
		case LINUX_unlinkat:
			result = renguin_sys_unlinkat((int)a1, a2, a3);
			break;
		case LINUX_rename:
			result = renguin_sys_renameat(LX_AT_FDCWD, a1, LX_AT_FDCWD, a2);
			break;
		case LINUX_renameat:
			result = renguin_sys_renameat((int)a1, a2, (int)a3, a4);
			break;
		case LINUX_renameat2:
			// RENAME_NOREPLACE/EXCHANGE/WHITEOUT are not supported yet.
			result = a5 != 0 ? -LX_EINVAL
				: renguin_sys_renameat((int)a1, a2, (int)a3, a4);
			break;
		case LINUX_umask:
			result = renguin_sys_umask(a1);
			break;
		case LINUX_statx:
			result = renguin_sys_statx((int)a1, a2, a3, a4, a5);
			break;

		// --- More file system calls (fsops.cpp) ---
		case LINUX_statfs:
			result = renguin_sys_statfs(a1, a2);
			break;
		case LINUX_fstatfs:
			result = renguin_sys_fstatfs((int)a1, a2);
			break;
		case LINUX_chmod:
			result = renguin_sys_fchmodat(LX_AT_FDCWD, a1, a2, 0);
			break;
		case LINUX_fchmod:
			result = renguin_sys_fchmod((int)a1, a2);
			break;
		case LINUX_fchmodat:
			result = renguin_sys_fchmodat((int)a1, a2, a3, 0);
			break;
		case LINUX_fchmodat2:
			result = renguin_sys_fchmodat((int)a1, a2, a3, a4);
			break;
		case LINUX_chown:
			result = renguin_sys_fchownat(LX_AT_FDCWD, a1, a2, a3, 0);
			break;
		case LINUX_lchown:
			result = renguin_sys_fchownat(LX_AT_FDCWD, a1, a2, a3,
				LX_AT_SYMLINK_NOFOLLOW);
			break;
		case LINUX_fchown:
			result = renguin_sys_fchown((int)a1, a2, a3);
			break;
		case LINUX_fchownat:
			result = renguin_sys_fchownat((int)a1, a2, a3, a4, a5);
			break;
		case LINUX_utimensat:
			result = renguin_sys_utimensat((int)a1, a2, a3, a4);
			break;
		case LINUX_utimes:
			result = renguin_sys_futimesat(LX_AT_FDCWD, a1, a2);
			break;
		case LINUX_futimesat:
			result = renguin_sys_futimesat((int)a1, a2, a3);
			break;
		case LINUX_utime:
			result = renguin_sys_utime(a1, a2);
			break;
		case LINUX_link:
			result = renguin_sys_linkat(LX_AT_FDCWD, a1, LX_AT_FDCWD, a2, 0);
			break;
		case LINUX_linkat:
			result = renguin_sys_linkat((int)a1, a2, (int)a3, a4, a5);
			break;
		case LINUX_symlink:
			result = renguin_sys_symlinkat(a1, LX_AT_FDCWD, a2);
			break;
		case LINUX_symlinkat:
			result = renguin_sys_symlinkat(a1, (int)a2, a3);
			break;
		case LINUX_mknod:
			result = renguin_sys_mknodat(LX_AT_FDCWD, a1, a2, a3);
			break;
		case LINUX_mknodat:
			result = renguin_sys_mknodat((int)a1, a2, a3, a4);
			break;
		case LINUX_creat:
			result = renguin_sys_openat(LX_AT_FDCWD, a1,
				LX_O_CREAT | LX_O_WRONLY | LX_O_TRUNC, a2);
			break;
		case LINUX_truncate:
			result = renguin_sys_truncate(a1, (int64)a2);
			break;
		case LINUX_fadvise64:
			result = renguin_sys_fadvise64((int)a1, (int64)a2, (int64)a3, a4);
			break;
		case LINUX_readahead:
			result = renguin_sys_readahead((int)a1, (int64)a2, a3);
			break;
		case LINUX_sync_file_range:
			result = renguin_sys_fadvise64((int)a1, 0, 0, 0) == -LX_EBADF
				? -LX_EBADF : 0;
			break;
		case LINUX_fallocate:
			result = renguin_sys_fallocate((int)a1, a2, (int64)a3, (int64)a4);
			break;
		case LINUX_sync:
			result = renguin_sys_sync();
			break;
		case LINUX_syncfs:
			result = renguin_sys_syncfs((int)a1);
			break;
		case LINUX_flock:
			result = renguin_sys_flock((int)a1, a2);
			break;
		case LINUX_sendfile:
			result = renguin_sys_sendfile((int)a1, (int)a2, a3, a4);
			break;
		// Extended attributes: the user. namespace is the file's Haiku
		// attributes (xattr.cpp); the others are EOPNOTSUPP, which ls, cp
		// and tar take as "no ACLs/attributes".
		case LINUX_setxattr:
			result = renguin_sys_setxattr(XATTR_PATH, a1, a2, a3, a4, a5);
			break;
		case LINUX_lsetxattr:
			result = renguin_sys_setxattr(XATTR_LINK, a1, a2, a3, a4, a5);
			break;
		case LINUX_fsetxattr:
			result = renguin_sys_setxattr(XATTR_FD, a1, a2, a3, a4, a5);
			break;
		case LINUX_getxattr:
			result = renguin_sys_getxattr(XATTR_PATH, a1, a2, a3, a4);
			break;
		case LINUX_lgetxattr:
			result = renguin_sys_getxattr(XATTR_LINK, a1, a2, a3, a4);
			break;
		case LINUX_fgetxattr:
			result = renguin_sys_getxattr(XATTR_FD, a1, a2, a3, a4);
			break;
		case LINUX_listxattr:
			result = renguin_sys_listxattr(XATTR_PATH, a1, a2, a3);
			break;
		case LINUX_llistxattr:
			result = renguin_sys_listxattr(XATTR_LINK, a1, a2, a3);
			break;
		case LINUX_flistxattr:
			result = renguin_sys_listxattr(XATTR_FD, a1, a2, a3);
			break;
		case LINUX_removexattr:
			result = renguin_sys_removexattr(XATTR_PATH, a1, a2);
			break;
		case LINUX_lremovexattr:
			result = renguin_sys_removexattr(XATTR_LINK, a1, a2);
			break;
		case LINUX_fremovexattr:
			result = renguin_sys_removexattr(XATTR_FD, a1, a2);
			break;
		// cp and others fall back to read/write; not logged.
		case LINUX_copy_file_range:
			result = -LX_ENOSYS;
			break;
		case LINUX_chroot:
			result = renguin_sys_chroot(a1);
			break;

		// R3a (security model section 4.3): mounts of a namespace's table,
		// openat2() on the same walk; file handles refused
		case LINUX_mount:
			result = renguin_sys_mount(a1, a2, a3, a4, a5);
			break;
		case LINUX_umount2:
			result = renguin_sys_umount2(a1, a2);
			break;
		// R3b: pivot_root() inside a mount namespace
		case LINUX_pivot_root:
			result = renguin_sys_pivot_root(a1, a2);
			break;
		case LINUX_openat2:
			result = renguin_sys_openat2((int)a1, a2, a3, a4);
			break;
		case LINUX_name_to_handle_at:
			result = renguin_sys_name_to_handle_at((int)a1, a2, a3, a4, a5);
			break;
		case LINUX_open_by_handle_at:
			result = renguin_sys_open_by_handle_at((int)a1, a2, a3);
			break;

		// --- Sockets (net.cpp) ---
		case LINUX_socket:
			result = renguin_sys_socket((int64)(int32)a1, a2,
				(int64)(int32)a3);
			break;
		case LINUX_socketpair:
			result = renguin_sys_socketpair((int64)(int32)a1, a2,
				(int64)(int32)a3, a4);
			break;
		case LINUX_bind:
			result = renguin_sys_bind((int)a1, a2, (uint32)a3);
			break;
		case LINUX_connect:
			result = renguin_sys_connect((int)a1, a2, (uint32)a3);
			break;
		case LINUX_listen:
			result = renguin_sys_listen((int)a1, (int64)(int32)a2);
			break;
		case LINUX_accept:
			result = renguin_sys_accept4((int)a1, a2, a3, 0);
			break;
		case LINUX_accept4:
			result = renguin_sys_accept4((int)a1, a2, a3, a4);
			break;
		case LINUX_getsockname:
			result = renguin_sys_getsockname((int)a1, a2, a3);
			break;
		case LINUX_getpeername:
			result = renguin_sys_getpeername((int)a1, a2, a3);
			break;
		case LINUX_shutdown:
			result = renguin_sys_shutdown((int)a1, (int64)(int32)a2);
			break;
		case LINUX_sendto:
			result = renguin_sys_sendto((int)a1, a2, a3, a4, a5,
				(uint32)a6);
			break;
		case LINUX_recvfrom:
			result = renguin_sys_recvfrom((int)a1, a2, a3, a4, a5, a6);
			break;
		case LINUX_sendmsg:
			result = renguin_sys_sendmsg((int)a1, a2, a3);
			break;
		case LINUX_recvmsg:
			result = renguin_sys_recvmsg((int)a1, a2, a3);
			break;
		case LINUX_sendmmsg:
			result = renguin_sys_sendmmsg((int)a1, a2, (uint32)a3, a4);
			break;
		case LINUX_recvmmsg:
			result = renguin_sys_recvmmsg((int)a1, a2, (uint32)a3, a4, a5);
			break;
		case LINUX_setsockopt:
			result = renguin_sys_setsockopt((int)a1, (int64)(int32)a2,
				(int64)(int32)a3, a4, (uint32)a5);
			break;
		case LINUX_getsockopt:
			result = renguin_sys_getsockopt((int)a1, (int64)(int32)a2,
				(int64)(int32)a3, a4, a5);
			break;

		// --- Event and memory descriptors on Renga's own (fds.cpp) ---
		case LINUX_epoll_create:
			result = renguin_sys_epoll_create((int64)(int32)a1);
			break;
		case LINUX_epoll_create1:
			result = renguin_sys_epoll_create1(a1);
			break;
		case LINUX_epoll_ctl:
			result = renguin_sys_epoll_ctl((int)a1, (int64)(int32)a2,
				(int)a3, a4);
			break;
		case LINUX_epoll_wait:
			result = renguin_sys_epoll_pwait((int)a1, a2, (int64)(int32)a3,
				(int64)(int32)a4, 0, 0);
			break;
		case LINUX_epoll_pwait:
			result = renguin_sys_epoll_pwait((int)a1, a2, (int64)(int32)a3,
				(int64)(int32)a4, a5, a6);
			break;
		case LINUX_epoll_pwait2:
			result = renguin_sys_epoll_pwait2((int)a1, a2, (int64)(int32)a3,
				a4, a5, a6);
			break;
		case LINUX_eventfd:
			result = renguin_sys_eventfd2(a1, 0);
			break;
		case LINUX_eventfd2:
			result = renguin_sys_eventfd2(a1, a2);
			break;
		case LINUX_timerfd_create:
			result = renguin_sys_timerfd_create((int64)(int32)a1, a2);
			break;
		case LINUX_timerfd_settime:
			result = renguin_sys_timerfd_settime((int)a1, a2, a3, a4);
			break;
		case LINUX_timerfd_gettime:
			result = renguin_sys_timerfd_gettime((int)a1, a2);
			break;
		case LINUX_signalfd:
			result = renguin_sys_signalfd4((int)a1, a2, a3, 0);
			break;
		case LINUX_signalfd4:
			result = renguin_sys_signalfd4((int)a1, a2, a3, a4);
			break;
		case LINUX_inotify_init:
			result = renguin_sys_inotify_init1(0);
			break;
		case LINUX_inotify_init1:
			result = renguin_sys_inotify_init1(a1);
			break;
		case LINUX_inotify_add_watch:
			result = renguin_sys_inotify_add_watch((int)a1, a2, a3);
			break;
		case LINUX_inotify_rm_watch:
			result = renguin_sys_inotify_rm_watch((int)a1, (int64)(int32)a2);
			break;
		case LINUX_memfd_create:
			result = renguin_sys_memfd_create(a1, a2);
			break;

		// --- Waiting for descriptors (poll.cpp) ---
		case LINUX_poll:
			result = renguin_sys_poll(a1, a2, (int64)a3);
			break;
		case LINUX_ppoll:
			result = renguin_sys_ppoll(a1, a2, a3, a4, a5);
			break;
		case LINUX_select:
			result = renguin_sys_select((int64)(int32)a1, a2, a3, a4, a5);
			break;
		case LINUX_pselect6:
			result = renguin_sys_pselect6((int64)(int32)a1, a2, a3, a4, a5,
				a6);
			break;

		// --- Descriptors (file.cpp) ---
		case LINUX_dup:
			result = renguin_sys_dup((int)a1);
			break;
		case LINUX_dup2:
			result = renguin_sys_dup3((int)a1, (int)a2, 0, true);
			break;
		case LINUX_dup3:
			result = renguin_sys_dup3((int)a1, (int)a2, a3, false);
			break;
		case LINUX_pipe:
			result = renguin_sys_pipe2(a1, 0);
			break;
		case LINUX_pipe2:
			result = renguin_sys_pipe2(a1, a2);
			break;
		case LINUX_fcntl:
			result = renguin_sys_fcntl((int)a1, a2, a3);
			break;

		// --- Memory (mem.cpp) ---
		case LINUX_brk:
			result = renguin_sys_brk(a1);
			break;
		case LINUX_mmap:
			result = renguin_sys_mmap(a1, a2, a3, a4, (int64)a5, (int64)a6);
			break;
		case LINUX_munmap:
			result = renguin_sys_munmap(a1, a2);
			break;
		case LINUX_mprotect:
			result = renguin_sys_mprotect(a1, a2, a3);
			break;
		case LINUX_mremap:
			result = renguin_sys_mremap(a1, a2, a3, a4, a5);
			break;
		case LINUX_msync:
			result = renguin_sys_msync(a1, a2, a3);
			break;
		case LINUX_madvise:
			result = renguin_sys_madvise(a1, a2, a3);
			break;
		case LINUX_mincore:
			result = renguin_sys_mincore(a1, a2, a3);
			break;

		// --- Time, TLS, misc (misc.cpp) ---
		case LINUX_arch_prctl:
			result = renguin_sys_arch_prctl(a1, a2);
			break;
		case LINUX_prctl:
			result = renguin_sys_prctl((int)a1, a2, a3, a4, a5);
			break;
		// R7: ptrace and another process's memory (ptrace.cpp)
		case LINUX_ptrace:
			result = renguin_sys_ptrace((int64)a1, (int64)a2, a3, a4);
			break;
		case LINUX_process_vm_readv:
			result = renguin_sys_process_vm((int64)(int32)a1, a2, a3, a4,
				a5, a6, false);
			break;
		case LINUX_process_vm_writev:
			result = renguin_sys_process_vm((int64)(int32)a1, a2, a3, a4,
				a5, a6, true);
			break;
		case LINUX_seccomp:
			result = renguin_sys_seccomp((uint32)a1, (uint32)a2, a3);
			break;
		case LINUX_set_tid_address:
			result = renguin_sys_set_tid_address(a1);
			break;
		case LINUX_uname:
			result = renguin_sys_uname(a1);
			break;
		case LINUX_getrandom:
			result = renguin_sys_getrandom(a1, a2, a3);
			break;
		case LINUX_clock_gettime:
			result = renguin_sys_clock_gettime(a1, a2);
			break;
		case LINUX_clock_getres:
			result = renguin_sys_clock_getres(a1, a2);
			break;
		case LINUX_gettimeofday:
			result = renguin_sys_gettimeofday(a1, a2);
			break;
		case LINUX_time:
			result = renguin_sys_time(a1);
			break;
		case LINUX_nanosleep:
			result = renguin_sys_nanosleep(a1, a2);
			break;
		case LINUX_clock_nanosleep:
			result = renguin_sys_clock_nanosleep(a1, a2, a3, a4);
			break;
		case LINUX_sched_yield:
			result = renguin_sys_sched_yield();
			break;

		// --- Process (process.cpp) ---
		case LINUX_getpid:
			result = renguin_sys_getpid();
			break;
		case LINUX_gettid:
			result = renguin_sys_gettid();
			break;
		case LINUX_getppid:
			result = renguin_sys_getppid();
			break;
		case LINUX_getpgrp:
			result = renguin_sys_getpgid(0);
			break;
		case LINUX_getpgid:
			result = renguin_sys_getpgid((int64)a1);
			break;
		case LINUX_getsid:
			result = renguin_sys_getsid((int64)a1);
			break;
		case LINUX_setpgid:
			result = renguin_sys_setpgid((int64)a1, (int64)a2);
			break;
		case LINUX_setsid:
			result = renguin_sys_setsid();
			break;
		case LINUX_getuid:
			result = renguin_sys_getuid();
			break;
		case LINUX_capget:
			result = renguin_sys_capget(a1, a2);
			break;
		case LINUX_capset:
			result = renguin_sys_capset(a1, a2);
			break;
		// batch 17 (R2): user namespaces (userns.cpp)
		case LINUX_unshare:
			result = renguin_sys_unshare(a1);
			break;
		case LINUX_setns:
			result = renguin_sys_setns((int)a1, (int)a2);
			break;
		case LINUX_geteuid:
			result = renguin_sys_geteuid();
			break;
		case LINUX_getgid:
			result = renguin_sys_getgid();
			break;
		case LINUX_getegid:
			result = renguin_sys_getegid();
			break;
		case LINUX_getresuid:
			result = renguin_sys_getresuid(a1, a2, a3);
			break;
		case LINUX_getresgid:
			result = renguin_sys_getresgid(a1, a2, a3);
			break;
		case LINUX_kill:
			result = renguin_sys_kill((int64)a1, (int64)a2);
			break;
		case LINUX_tgkill:
			result = renguin_sys_tgkill((int64)a1, (int64)a2, (int64)a3);
			break;
		case LINUX_tkill:
			result = renguin_sys_tgkill(-1, (int64)a1, (int64)a2);
			break;
		case LINUX_setuid:
			result = renguin_sys_setresuid(a1, (uint32)-1, (uint32)-1, true);
			break;
		case LINUX_setgid:
			result = renguin_sys_setresgid(a1, (uint32)-1, (uint32)-1, true);
			break;
		case LINUX_setreuid:
			result = renguin_sys_setresuid(a1, a2, (uint32)-1, false);
			break;
		case LINUX_setregid:
			result = renguin_sys_setresgid(a1, a2, (uint32)-1, false);
			break;
		case LINUX_setresuid:
			result = renguin_sys_setresuid(a1, a2, a3, false);
			break;
		case LINUX_setresgid:
			result = renguin_sys_setresgid(a1, a2, a3, false);
			break;
		case LINUX_setfsuid:
			result = renguin_sys_setfsuid(a1);
			break;
		case LINUX_setfsgid:
			result = renguin_sys_setfsgid(a1);
			break;
		case LINUX_getgroups:
			result = renguin_sys_getgroups((int64)a1, a2);
			break;
		case LINUX_setgroups:
			result = renguin_sys_setgroups((int64)a1, a2);
			break;
		case LINUX_sysinfo:
			result = renguin_sys_sysinfo(a1);
			break;
		case LINUX_times:
			result = renguin_sys_times(a1);
			break;
		case LINUX_getrusage:
			result = renguin_sys_getrusage((int64)a1, a2);
			break;
		case LINUX_getpriority:
			result = renguin_sys_getpriority((int64)(int32)a1,
				(int64)(int32)a2);
			break;
		case LINUX_setpriority:
			result = renguin_sys_setpriority((int64)(int32)a1,
				(int64)(int32)a2, (int64)(int32)a3);
			break;
		case LINUX_sched_getscheduler:
			result = renguin_sys_sched_getscheduler((int64)a1);
			break;
		case LINUX_sched_setscheduler:
			result = renguin_sys_sched_setscheduler((int64)a1, a2, a3);
			break;
		case LINUX_sched_getparam:
			result = renguin_sys_sched_getparam((int64)a1, a2);
			break;
		case LINUX_sched_setparam:
			result = renguin_sys_sched_setparam((int64)a1, a2);
			break;
		case LINUX_sched_get_priority_max:
			result = renguin_sys_sched_get_priority(a1, true);
			break;
		case LINUX_sched_get_priority_min:
			result = renguin_sys_sched_get_priority(a1, false);
			break;
		case LINUX_sched_rr_get_interval:
			result = renguin_sys_sched_rr_get_interval((int64)a1, a2);
			break;
		case LINUX_personality:
			result = renguin_sys_personality(a1);
			break;
		// Memory locking: Haiku does not page out locked memory on request
		// from userland; accepted as Linux would for small amounts.
		case LINUX_mlock:
		case LINUX_munlock:
		case LINUX_mlock2:
		case LINUX_mlockall:
		case LINUX_munlockall:
			result = 0;
			break;
		case LINUX_prlimit64:
			result = renguin_sys_prlimit64((int64)a1, a2, a3, a4);
			break;
		case LINUX_getrlimit:
			result = renguin_sys_prlimit64(0, a1, 0, a2);
			break;
		case LINUX_setrlimit:
			result = renguin_sys_prlimit64(0, a1, a2, 0);
			break;
		case LINUX_rt_sigaction:
			result = renguin_sys_rt_sigaction(a1, a2, a3, a4);
			break;
		case LINUX_rt_sigprocmask:
			result = renguin_sys_rt_sigprocmask(a1, a2, a3, a4);
			break;
		case LINUX_sigaltstack:
			result = renguin_sys_sigaltstack(a1, a2);
			break;
		case LINUX_rt_sigreturn:
			result = renguin_sys_rt_sigreturn();
			break;
		case LINUX_rt_sigpending:
			result = renguin_sys_rt_sigpending(a1, a2);
			break;
		case LINUX_rt_sigsuspend:
			result = renguin_sys_rt_sigsuspend(a1, a2);
			break;
		case LINUX_pause:
			result = renguin_sys_pause();
			break;
		case LINUX_rt_sigtimedwait:
			result = renguin_sys_rt_sigtimedwait(a1, a2, a3, a4);
			break;
		case LINUX_rt_sigqueueinfo:
			result = renguin_sys_rt_sigqueueinfo((int64)(int32)a1, a2, a3);
			break;
		case LINUX_rt_tgsigqueueinfo:
			result = renguin_sys_rt_tgsigqueueinfo((int64)(int32)a1,
				(int64)(int32)a2, a3, a4);
			break;
		case LINUX_setitimer:
			result = renguin_sys_setitimer(a1, a2, a3);
			break;
		case LINUX_getitimer:
			result = renguin_sys_getitimer(a1, a2);
			break;
		case LINUX_alarm:
			result = renguin_sys_alarm(a1);
			break;

		// --- System V IPC (ipc.cpp) ---
		case LINUX_shmget:
			result = renguin_sys_shmget(a1, a2, a3);
			break;
		case LINUX_shmat:
			result = renguin_sys_shmat(a1, a2, a3);
			break;
		case LINUX_shmdt:
			result = renguin_sys_shmdt(a1);
			break;
		case LINUX_shmctl:
			result = renguin_sys_shmctl(a1, a2, a3);
			break;
		case LINUX_semget:
			result = renguin_sys_semget(a1, a2, a3);
			break;
		case LINUX_semop:
			result = renguin_sys_semtimedop(a1, a2, a3, 0);
			break;
		case LINUX_semtimedop:
			result = renguin_sys_semtimedop(a1, a2, a3, a4);
			break;
		case LINUX_semctl:
			result = renguin_sys_semctl(a1, a2, a3, a4);
			break;
		case LINUX_msgget:
			result = renguin_sys_msgget(a1, a2);
			break;
		case LINUX_msgsnd:
			result = renguin_sys_msgsnd(a1, a2, a3, a4);
			break;
		case LINUX_msgrcv:
			result = renguin_sys_msgrcv(a1, a2, a3, a4, a5);
			break;
		case LINUX_msgctl:
			result = renguin_sys_msgctl(a1, a2, a3);
			break;

		// --- POSIX timers (timers.cpp) ---
		case LINUX_timer_create:
			result = renguin_sys_timer_create(a1, a2, a3);
			break;
		case LINUX_timer_settime:
			result = renguin_sys_timer_settime(a1, a2, a3, a4);
			break;
		case LINUX_timer_gettime:
			result = renguin_sys_timer_gettime(a1, a2);
			break;
		case LINUX_timer_getoverrun:
			result = renguin_sys_timer_getoverrun(a1);
			break;
		case LINUX_timer_delete:
			result = renguin_sys_timer_delete(a1);
			break;

		// --- Process creation (exec.cpp) ---
		case LINUX_clone:
			// x86-64 argument order: flags, newsp, parent_tid, child_tid, tls
			result = renguin_sys_clone(a1, a2, a3, a4, a5);
			break;
		case LINUX_fork:
			result = renguin_sys_fork();
			break;
		case LINUX_vfork:
			result = renguin_sys_vfork();
			break;
		case LINUX_execve:
			result = renguin_sys_execve(a1, a2, a3);
			break;
		case LINUX_wait4:
			result = renguin_sys_wait4((int64)a1, a2, a3, a4);
			break;
		case LINUX_waitid:
			result = renguin_sys_waitid((int)a1, (int64)(int32)a2, a3, a4, a5);
			break;
		case LINUX_close_range:
			result = renguin_sys_close_range((uint32)a1, (uint32)a2, a3);
			break;

		// --- Process exit (handled inline) ---
		case LINUX_clone3:
			result = renguin_sys_clone3(a1, a2);
			break;
		case LINUX_exit:
			// Ends the calling thread (threads.cpp). Ending the main thread
			// ends the team with this status.
			renguin_ptrace_exit_event((int)(a1 & 0xff));
			renguin_thread_exit((status_t)(a1 & 0xff));
			frame->ax = 0;
			return;
		case LINUX_exit_group:
		{
			// A record of Linux programs that end with an error status
			// (capped), for diagnosing multi-process programs.
			static int32 sExitsLogged = 0;
			if ((a1 & 0xff) != 0 && atomic_add(&sExitsLogged, 1) < 32) {
				dprintf("renguin: team %" B_PRId32 " (%s): exit_group(%"
					B_PRIu64 ")\n", thread->team->id, thread->team->Name(),
					a1 & 0xff);
			}
			renguin_ptrace_exit_event((int)(a1 & 0xff));
			// R16 PR 3: every thread releases its own robust futexes as it
			// dies (renguin_thread_exiting(), the kernel's thread-exit
			// hook), this one included
			_user_exit_team((status_t)(a1 & 0xff));
			frame->ax = 0;
			return;
		}

		// --- Threads and futexes (threads.cpp, futex.cpp) ---
		case LINUX_futex:
			result = renguin_sys_futex(a1, a2, a3, a4, a5, a6);
			break;
		// R16 PR 2: Wine's and Proton's fsync (futex.cpp)
		case LINUX_futex_waitv:
			result = renguin_sys_futex_waitv(a1, a2, a3, a4, a5);
			break;
		// R4 PR B: the names of the caller's UTS namespace (simplens.cpp)
		case LINUX_sethostname:
			result = renguin_sys_set_uts_name(a1, (int64)a2, false);
			break;
		case LINUX_setdomainname:
			result = renguin_sys_set_uts_name(a1, (int64)a2, true);
			break;
		// R4: process descriptors (pidns.cpp, the kernel's pidfd object)
		case LINUX_pidfd_open:
			result = renguin_sys_pidfd_open((int64)(int32)a1, a2);
			break;
		case LINUX_pidfd_send_signal:
			result = renguin_sys_pidfd_send_signal((int)a1, (int64)(int32)a2,
				a3, a4);
			break;
		case LINUX_pidfd_getfd:
			result = renguin_sys_pidfd_getfd((int)a1, (int)a2, a3);
			break;
		case LINUX_set_robust_list:
			result = renguin_sys_set_robust_list(a1, a2);
			break;
		case LINUX_get_robust_list:
			result = renguin_sys_get_robust_list((int64)(int32)a1, a2, a3);
			break;
		case LINUX_sched_getaffinity:
			result = renguin_sys_sched_getaffinity((int64)(int32)a1, a2, a3);
			break;
		case LINUX_sched_setaffinity:
			result = renguin_sys_sched_setaffinity((int64)(int32)a1, a2, a3);
			break;
		case LINUX_getcpu:
			result = renguin_sys_getcpu(a1, a2, a3);
			break;
		case LINUX_membarrier:
			result = renguin_sys_membarrier((int64)(int32)a1, (uint32)a2,
				(int64)(int32)a3);
			break;

		// No restartable-sequence support; glibc/musl fall back when told so.
		case LINUX_rseq:
			result = -LX_ENOSYS;
			break;

		// R19: what a Linux kernel answers an unprivileged program, or one
		// built without the feature; no "unimplemented" syslog line.
		// Privileged operations on the machine itself, which Renguin never
		// grants (Renga's own tools do them): EPERM.
		case LINUX_init_module: case LINUX_finit_module:
		case LINUX_delete_module: case LINUX_kexec_load:
		case LINUX_kexec_file_load: case LINUX_swapon: case LINUX_swapoff:
		case LINUX_reboot: case LINUX_iopl: case LINUX_ioperm:
		case LINUX_acct: case LINUX_vhangup: case LINUX_settimeofday:
		case LINUX_clock_settime:
			result = -LX_EPERM;
			break;
		// syslog(): Linux's dmesg_restrict; only SYSLOG_ACTION_CLOSE (0)
		// and SYSLOG_ACTION_OPEN (1), no-ops, succeed.
		case LINUX_syslog:
			result = ((int32)a1 == 0 || (int32)a1 == 1) ? 0 : -LX_EPERM;
			break;
		// adjtimex()/clock_adjtime(): setting the clock is EPERM; a read
		// (modes 0) is answered by renguin_sys_adjtimex().
		case LINUX_adjtimex:
			result = renguin_sys_adjtimex(LINUX_CLOCK_REALTIME_ID, a1);
			break;
		case LINUX_clock_adjtime:
			result = renguin_sys_adjtimex((int32)a1, a2);
			break;
		// Kernel features Renga does not have; Linux built without them
		// answers ENOSYS too, and their users fall back: Linux AIO
		// (CONFIG_AIO; libaio users fall back to threads), io_uring,
		// kernel keys (CONFIG_KEYS), BPF, perf events, fanotify,
		// userfaultfd, NUMA memory policies, protection keys' allocation
		// is ENOSPC (below), the mount API of Linux 5.2 (util-linux falls
		// back to mount()), Landlock, secret memory, quotas, shadow
		// stacks, cachestat, kcmp, process_madvise and process_mrelease,
		// and the removed or obsolete sysctl, sysfs, ustat,
		// lookup_dcookie and remap_file_pages; modify_ldt on x86-64
		// (CONFIG_MODIFY_LDT_SYSCALL=n; the i386 one is R13b's).
		case LINUX_io_setup: case LINUX_io_destroy: case LINUX_io_getevents:
		case LINUX_io_submit: case LINUX_io_cancel: case LINUX_io_pgetevents:
		case LINUX_io_uring_setup: case LINUX_io_uring_enter:
		case LINUX_io_uring_register:
		case LINUX_add_key: case LINUX_request_key: case LINUX_keyctl:
		case LINUX_bpf: case LINUX_perf_event_open:
		case LINUX_fanotify_init: case LINUX_fanotify_mark:
		case LINUX_userfaultfd:
		case LINUX_mbind: case LINUX_set_mempolicy: case LINUX_get_mempolicy:
		case LINUX_migrate_pages: case LINUX_move_pages:
		case LINUX_set_mempolicy_home_node:
		case LINUX_open_tree: case LINUX_move_mount: case LINUX_fsopen:
		case LINUX_fsconfig: case LINUX_fsmount: case LINUX_fspick:
		case LINUX_mount_setattr:
		case LINUX_landlock_create_ruleset: case LINUX_landlock_add_rule:
		case LINUX_landlock_restrict_self:
		case LINUX_memfd_secret: case LINUX_quotactl: case LINUX_quotactl_fd:
		case LINUX_map_shadow_stack: case LINUX_cachestat: case LINUX_kcmp:
		case LINUX_process_madvise: case LINUX_process_mrelease:
		case LINUX_sysctl: case LINUX_sysfs: case LINUX_ustat:
		case LINUX_lookup_dcookie: case LINUX_remap_file_pages:
		case LINUX_modify_ldt:
			result = -LX_ENOSYS;
			break;
		// Memory protection keys as on a CPU without them: no key can be
		// allocated (ENOSPC), none freed (EINVAL), and pkey_mprotect()
		// with key -1 is mprotect() (glibc and Linux define it so).
		case LINUX_pkey_alloc:
			result = ((uint32)a1 != 0) ? -LX_EINVAL : -LX_ENOSPC;
			break;
		case LINUX_pkey_free:
			result = -LX_EINVAL;
			break;
		case LINUX_pkey_mprotect:
			result = (int32)a4 == -1 ? renguin_sys_mprotect(a1, a2, a3)
				: -LX_EINVAL;
			break;
		// R19: splice(), tee() and vmsplice() by copying (fsops.cpp)
		case LINUX_splice:
			result = renguin_sys_splice((int)a1, a2, (int)a3, a4, a5,
				(uint32)a6);
			break;
		case LINUX_tee:
			result = renguin_sys_tee((int)a1, (int)a2, a3, (uint32)a4);
			break;
		case LINUX_vmsplice:
			result = renguin_sys_vmsplice((int)a1, a2, a3, (uint32)a4);
			break;
		// R19: the old getdents() with struct linux_dirent (file.cpp)
		case LINUX_getdents:
			result = renguin_sys_getdents((int)a1, a2, a3);
			break;
		// R19: restart_syscall() continues a call the kernel interrupted
		// with ERESTART_RESTARTBLOCK; Renguin never answers that (its
		// interrupted sleeps restart with their remaining time or end with
		// EINTR), so there is nothing to continue: EINTR, as Linux answers
		// a thread without a restart block.
		case LINUX_restart_syscall:
			result = -LX_EINTR;
			break;
		case LINUX_execveat:
			result = renguin_sys_execveat((int64)(int32)a1, a2, a3, a4, a5);
			break;
		case LINUX_sched_getattr:
			result = renguin_sys_sched_getattr((int64)(int32)a1, a2,
				(uint32)a3, (uint32)a4);
			break;
		case LINUX_sched_setattr:
			result = renguin_sys_sched_setattr((int64)(int32)a1, a2,
				(uint32)a3);
			break;
		// R19: POSIX message queues on Renga's native ones (mqueue.cpp)
		case LINUX_mq_open:
			result = renguin_sys_mq_open(a1, a2, a3, a4);
			break;
		case LINUX_mq_unlink:
			result = renguin_sys_mq_unlink(a1);
			break;
		case LINUX_mq_timedsend:
			result = renguin_sys_mq_timedsend(a1, a2, a3, a4, a5);
			break;
		case LINUX_mq_timedreceive:
			result = renguin_sys_mq_timedreceive(a1, a2, a3, a4, a5);
			break;
		case LINUX_mq_notify:
			result = renguin_sys_mq_notify(a1, a2);
			break;
		case LINUX_mq_getsetattr:
			result = renguin_sys_mq_getsetattr(a1, a2, a3);
			break;
		// I/O priorities: Haiku has none; the default (best effort, level
		// 4) is reported and the classes a user may set are accepted.
		case LINUX_ioprio_get:
			result = renguin_sys_ioprio((int32)a1, (int32)a2, -1);
			break;
		case LINUX_ioprio_set:
			result = renguin_sys_ioprio((int32)a1, (int32)a2, (int32)a3);
			break;

		default:
			log_unimplemented((uint32)number);
			result = -LX_ENOSYS;
			break;
	}

	// R13b PR 3: the results back into the i386 structures
	if (converted) {
		result = renguin_i386_finish(&i386Call, result);
		threadData->compat_nested_ok = false;
	}

	// R4: process group and session IDs come back as the namespace's
	// numbers (0 for a group whose leader it cannot see)
	if (pidNamespace && result > 0 && (number == LINUX_getpgrp
			|| number == LINUX_getpgid || number == LINUX_getsid)) {
		result = renguin_pid_view((int32)result);
	}

	// Calls Linux restarts with ERESTARTSYS when a signal interrupts them
	// before they transfer anything: again after the signal if it had no
	// handler or an SA_RESTART one, EINTR otherwise. Haiku's own versions
	// just fail with EINTR; Haiku's restartable calls (wait4, F_SETLKW)
	// have set the flag already.
	if (result == -LX_EINTR) {
		switch (number) {
			case LINUX_read:
			case LINUX_write:
			case LINUX_readv:
			case LINUX_writev:
			case LINUX_pread64:
			case LINUX_pwrite64:
			case LINUX_ioctl:
			case LINUX_open:
			case LINUX_openat:
			case LINUX_creat:
			case LINUX_flock:
			case LINUX_sendfile:
			case LINUX_sendto:
			case LINUX_recvfrom:
			case LINUX_sendmsg:
			case LINUX_recvmsg:
			case LINUX_futex_waitv:
				// (futex_waitv: R16 PR 3, #143 review; its timeout is
				// absolute, so the restarted call keeps it)
				renguin_set_restart(RENGUIN_RESTART_SYS, NULL);
				break;
		}
	}

	trace_call((uint32)number, a1, a2, a3, result);
	frame->ax = (uint64)result;

	// R7: events of this call (fork, clone, ...) and the
	// syscall-exit-stop
	renguin_ptrace_syscall_exit(frame);
}
