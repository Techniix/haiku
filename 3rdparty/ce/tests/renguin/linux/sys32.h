/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * i386 Linux programs without libc (batch 18, roadmap R13b PR 3): the
 * call stub (int $0x80, arguments in ebx, ecx, edx, esi, edi, ebp), the
 * i386 call numbers (FreeBSD's linux32 syscalls.master, facts of the
 * ABI), a few i386 layouts and small helpers. Each program defines
 * start(), which the _start below calls with the initial stack pointer.
 */

#ifndef RENGUIN_TEST_SYS32_H
#define RENGUIN_TEST_SYS32_H

#pragma GCC diagnostic ignored "-Wunused-function"

#define NR_exit				1
#define NR_fork				2
#define NR_read				3
#define NR_write			4
#define NR_open				5
#define NR_close			6
#define NR_waitpid			7
#define NR_unlink			10
#define NR_lseek			19
#define NR_execve			11
#define NR_time				13
#define NR_getpid			20
#define NR_kill				37
#define NR_mkdir			39
#define NR_rmdir			40
#define NR_pipe				42
#define NR_times			43
#define NR_brk				45
#define NR_signal			48
#define NR_ioctl			54
#define NR_fcntl			55
#define NR_sigaction		67
#define NR_sigpending		73
#define NR_setrlimit		75
#define NR_old_getrlimit	76
#define NR_getrusage		77
#define NR_gettimeofday		78
#define NR_mmap				90
#define NR_munmap			91
#define NR_ftruncate		93
#define NR_statfs			99
#define NR_socketcall		102
#define NR_setitimer		104
#define NR_getitimer		105
#define NR_newstat			106
#define NR_newfstat			108
#define NR_wait4			114
#define NR_sysinfo			116
#define NR_ipc				117
#define NR_sigreturn		119
#define NR_uname			122
#define NR_sigprocmask		126
#define NR_llseek			140
#define NR_getdents			141
#define NR_select			142
#define NR_readv			145
#define NR_writev			146
#define NR_nanosleep		162
#define NR_poll				168
#define NR_rt_sigreturn		173
#define NR_rt_sigaction		174
#define NR_rt_sigprocmask	175
#define NR_rt_sigtimedwait	177
#define NR_pread64			180
#define NR_pwrite64			181
#define NR_sigaltstack		186
#define NR_ugetrlimit		191
#define NR_mmap2			192
#define NR_truncate64		193
#define NR_ftruncate64		194
#define NR_stat64			195
#define NR_lstat64			196
#define NR_fstat64			197
#define NR_getdents64		220
#define NR_fcntl64			221
#define NR_gettid			224
#define NR_futex			240
#define NR_fadvise64		250
#define NR_exit_group		252
#define NR_clock_gettime	265
#define NR_clock_getres		266
#define NR_clock_nanosleep	267
#define NR_statfs64			268
#define NR_fstatfs64		269
#define NR_tgkill			270
#define NR_fadvise64_64		272
#define NR_openat			295
#define NR_fstatat64		300
#define NR_pselect6			308
#define NR_ppoll			309
#define NR_utimensat		320
#define NR_fallocate		324
#define NR_preadv			333
#define NR_pwritev			334
#define NR_prlimit64		340
#define NR_socketpair		360
#define NR_sendmsg			370
#define NR_recvmsg			372
#define NR_semget			393
#define NR_semctl			394
#define NR_shmget			395
#define NR_shmctl			396
#define NR_shmat			397
#define NR_shmdt			398
#define NR_msgget			399
#define NR_msgsnd			400
#define NR_msgrcv			401
#define NR_msgctl			402
#define NR_clock_gettime64	403
#define NR_clock_getres64	406
#define NR_clock_nanosleep64 407
#define NR_utimensat64		412
#define NR_ppoll64			414

#define NULL ((void*)0)

typedef unsigned char		u8;
typedef unsigned short		u16;
typedef unsigned int		u32;
typedef unsigned long long	u64;
typedef long long			s64;

static long
call(long nr, long a, long b, long c, long d, long e, long f)
{
	long result;
	__asm__ volatile(
		"push %%ebp\n\t"
		"mov %7, %%ebp\n\t"
		"int $0x80\n\t"
		"pop %%ebp"
		: "=a"(result)
		: "a"(nr), "b"(a), "c"(b), "d"(c), "S"(d), "D"(e), "m"(f)
		: "memory");
	return result;
}

#define call0(n)				call((n), 0, 0, 0, 0, 0, 0)
#define call1(n, a)				call((n), (long)(a), 0, 0, 0, 0, 0)
#define call2(n, a, b)			call((n), (long)(a), (long)(b), 0, 0, 0, 0)
#define call3(n, a, b, c)		call((n), (long)(a), (long)(b), (long)(c), \
	0, 0, 0)
#define call4(n, a, b, c, d)	call((n), (long)(a), (long)(b), (long)(c), \
	(long)(d), 0, 0)
#define call5(n, a, b, c, d, e)	call((n), (long)(a), (long)(b), (long)(c), \
	(long)(d), (long)(e), 0)
#define call6(n, a, b, c, d, e, f)	call((n), (long)(a), (long)(b), \
	(long)(c), (long)(d), (long)(e), (long)(f))

void*
memset(void* to, int value, unsigned size)
{
	u8* bytes = to;
	while (size-- > 0)
		*bytes++ = (u8)value;
	return to;
}

void*
memcpy(void* to, const void* from, unsigned size)
{
	u8* d = to;
	const u8* s = from;
	while (size-- > 0)
		*d++ = *s++;
	return to;
}

static unsigned
length(const char* text)
{
	unsigned n = 0;
	while (text[n] != '\0')
		n++;
	return n;
}

static int
same(const char* a, const char* b)
{
	while (*a != '\0' && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

static void
put(const char* text)
{
	call3(NR_write, 1, text, length(text));
}

static void
say(const char* text)
{
	put(text);
	put("\n");
}

/* "name" or "name: FAIL <n>" (n: the first failing step) */
static void
check(const char* name, int failedStep)
{
	if (failedStep == 0) {
		say(name);
		return;
	}
	char number[12];
	int i = sizeof(number) - 1;
	number[i] = '\0';
	unsigned value = failedStep < 0 ? -failedStep : failedStep;
	do {
		number[--i] = '0' + value % 10;
		value /= 10;
	} while (value != 0);
	if (failedStep < 0)
		number[--i] = '-';
	put(name);
	put(": FAIL ");
	say(number + i);
}

static void
quit(int status)
{
	call1(NR_exit_group, status);
	for (;;)
		;
}

/* i386 layouts (the Linux i386 ABI) */

struct timespec32 {
	int		tv_sec;
	int		tv_nsec;
};

struct timespec64 {
	s64		tv_sec;
	s64		tv_nsec;
};

struct timeval32 {
	int		tv_sec;
	int		tv_usec;
};

struct iovec32 {
	u32		base;
	u32		len;
};

/* struct stat64 of i386 (96 bytes, packed as the kernel's) */
struct stat64_32 {
	u64		st_dev;
	u32		__pad0;
	u32		__st_ino;
	u32		st_mode;
	u32		st_nlink;
	u32		st_uid;
	u32		st_gid;
	u64		st_rdev;
	u32		__pad3;
	s64		st_size __attribute__((packed));
	u32		st_blksize;
	u64		st_blocks;
	u32		st_atime_;
	u32		st_atime_nsec;
	u32		st_mtime_;
	u32		st_mtime_nsec;
	u32		st_ctime_;
	u32		st_ctime_nsec;
	u64		st_ino;
} __attribute__((packed));

#define I386_SIGUSR1	10
#define I386_SIGSEGV	11
#define I386_SIGUSR2	12
#define I386_SIGALRM	14
#define I386_SIGCHLD	17

#define SA_SIGINFO		0x00000004
#define SA_RESTORER		0x04000000
#define SA_RESTART		0x10000000
#define SA_NODEFER		0x40000000

/* the kernel's struct sigaction of i386 (rt_sigaction, 174) */
struct sigaction32 {
	u32		handler;
	u32		flags;
	u32		restorer;
	u32		mask[2];
};

/* the old one (sigaction, 67) */
struct old_sigaction32 {
	u32		handler;
	u32		mask;
	u32		flags;
	u32		restorer;
};

struct sigcontext32 {
	u16		gs, __gsh, fs, __fsh, es, __esh, ds, __dsh;
	u32		edi, esi, ebp, esp, ebx, edx, ecx, eax;
	u32		trapno, err, eip;
	u16		cs, __csh;
	u32		eflags, esp_at_signal;
	u16		ss, __ssh;
	u32		fpstate;
	u32		oldmask, cr2;
};

struct ucontext32 {
	u32					uc_flags;
	u32					uc_link;
	u32					ss_sp;
	int					ss_flags;
	u32					ss_size;
	struct sigcontext32	uc_mcontext;
	u32					uc_sigmask[2];
};

struct siginfo32 {
	int		si_signo;
	int		si_errno;
	int		si_code;
	union {
		int		pad[29];
		struct {
			int		pid;
			u32		uid;
			int		value;
		} rt;
		struct {
			u32		addr;
		} fault;
		struct {
			int		pid;
			u32		uid;
			int		status;
			int		utime;
			int		stime;
		} child;
	};
};

/* the trampolines glibc's i386 port uses (sigaction.c's RESTORE) */
void restore_rt32(void);
void restore32(void);
__asm__(
	".text\n"
	"restore_rt32:\n"
	"	movl $173, %eax\n"
	"	int $0x80\n"
	"restore32:\n"
	"	popl %eax\n"
	"	movl $119, %eax\n"
	"	int $0x80\n");

void start(unsigned long* stack);

__asm__(
	".globl _start\n"
	"_start:\n"
	"	movl %esp, %eax\n"
	"	andl $-16, %esp\n"
	"	subl $12, %esp\n"
	"	pushl %eax\n"
	"	call start\n"
	"	hlt\n");

#endif
