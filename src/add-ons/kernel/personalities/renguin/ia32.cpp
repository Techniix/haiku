/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * i386 layouts (batch 18, roadmap R13b PR 3): the structures an i386
 * Linux program passes to int $0x80 calls are converted to and from the
 * x86-64 ones the handlers take.
 *
 * syscall.cpp's renguin_i386_translate() maps an i386 call to the x86-64
 * call that does the same and names a converter here (renguin_i386_call::
 * kind). After the seccomp check, ptrace's entry stop, the PID-namespace
 * translation and the scratch-window rewrite of the arguments,
 * renguin_i386_prepare() converts the program's i386 structures into
 * x86-64 ones in the calling thread's scratch area, and points the
 * arguments at them; the x86-64 handler runs; renguin_i386_finish()
 * converts its results back into the program's i386 structures.
 *
 * The converted structures lie at the top of the scratch area, which
 * renguin_scratch_init() then leaves alone for this call
 * (renguin_compat_scratch(), usermem.cpp). Only the kernel writes there,
 * and every pointer the program gave stays below 4 GiB (zero-extended),
 * so none can name it. The program's structures are each read once.
 *
 * Model (M-6): FreeBSD's Linuxulator, sys/amd64/linux32/linux.h and
 * linux32_machdep.c, and sys/compat/linux (linux_stats.c, linux_socket.c,
 * linux_ipc.c, linux_time.c, linux_misc.c), freebsd-src main at
 * b50c2ed425e85abfc652f7c5b7d6e2f8537727a1, BSD-3-Clause/BSD-2-Clause:
 * the layouts (facts of the i386 ABI) and the conversion approach
 * (copyin, convert, call the native implementation, convert back). No
 * text was copied; docs/THIRD-PARTY-IMPORTS.md lists it.
 */


#include "renguin.h"
#include "linux_defs.h"

#include <string.h>
#include <sys/stat.h>

#include <KernelExport.h>

#include <AutoDeleter.h>

#include <arch/x86/descriptors.h>
#include <arch/x86/64/iframe.h>
#include <thread.h>
#include <util/AutoLock.h>
#include <vfs.h>


// #pragma mark - i386 layouts


struct i386_timespec {
	int32	tv_sec;
	int32	tv_nsec;
};

struct i386_timeval {
	int32	tv_sec;
	int32	tv_usec;
};

struct i386_iovec {
	uint32	iov_base;
	uint32	iov_len;
};

struct i386_stat64 {
	uint64	st_dev;
	uint32	__pad0;
	uint32	__st_ino;
	uint32	st_mode;
	uint32	st_nlink;
	uint32	st_uid;
	uint32	st_gid;
	uint64	st_rdev;
	uint32	__pad3;
	int64	st_size;
	uint32	st_blksize;
	uint64	st_blocks;
	uint32	st_atime_sec;
	uint32	st_atime_nsec;
	uint32	st_mtime_sec;
	uint32	st_mtime_nsec;
	uint32	st_ctime_sec;
	uint32	st_ctime_nsec;
	uint64	st_ino;
} _PACKED;
static_assert(sizeof(i386_stat64) == 96, "i386 struct stat64");

struct i386_stat {
	uint32	st_dev;
	uint32	st_ino;
	uint16	st_mode;
	uint16	st_nlink;
	uint16	st_uid;
	uint16	st_gid;
	uint32	st_rdev;
	uint32	st_size;
	uint32	st_blksize;
	uint32	st_blocks;
	uint32	st_atime_sec;
	uint32	st_atime_nsec;
	uint32	st_mtime_sec;
	uint32	st_mtime_nsec;
	uint32	st_ctime_sec;
	uint32	st_ctime_nsec;
	uint32	__unused4;
	uint32	__unused5;
};
static_assert(sizeof(i386_stat) == 64, "i386 struct stat");

struct x86_statfs {
	int64	f_type;
	int64	f_bsize;
	uint64	f_blocks;
	uint64	f_bfree;
	uint64	f_bavail;
	uint64	f_files;
	uint64	f_ffree;
	int32	f_fsid[2];
	int64	f_namelen;
	int64	f_frsize;
	int64	f_flags;
	int64	f_spare[4];
};
static_assert(sizeof(x86_statfs) == 120, "x86-64 struct statfs");

struct i386_statfs {
	uint32	f_type;
	uint32	f_bsize;
	uint32	f_blocks;
	uint32	f_bfree;
	uint32	f_bavail;
	uint32	f_files;
	uint32	f_ffree;
	int32	f_fsid[2];
	uint32	f_namelen;
	uint32	f_frsize;
	uint32	f_flags;
	uint32	f_spare[4];
};
static_assert(sizeof(i386_statfs) == 64, "i386 struct statfs");

struct i386_statfs64 {
	uint32	f_type;
	uint32	f_bsize;
	uint64	f_blocks;
	uint64	f_bfree;
	uint64	f_bavail;
	uint64	f_files;
	uint64	f_ffree;
	int32	f_fsid[2];
	uint32	f_namelen;
	uint32	f_frsize;
	uint32	f_flags;
	uint32	f_spare[4];
} _PACKED;
static_assert(sizeof(i386_statfs64) == 84, "i386 struct statfs64");

struct i386_flock {
	int16	l_type;
	int16	l_whence;
	int32	l_start;
	int32	l_len;
	int32	l_pid;
};

struct i386_flock64 {
	int16	l_type;
	int16	l_whence;
	int64	l_start;
	int64	l_len;
	int32	l_pid;
} _PACKED;
static_assert(sizeof(i386_flock64) == 24, "i386 struct flock64");

struct i386_rusage {
	i386_timeval	ru_utime;
	i386_timeval	ru_stime;
	int32			rest[14];
};
static_assert(sizeof(i386_rusage) == 72, "i386 struct rusage");

struct x86_rusage {
	linux_timeval	ru_utime;
	linux_timeval	ru_stime;
	int64			rest[14];
};

struct x86_sysinfo {
	int64	uptime;
	uint64	loads[3];
	uint64	ram[6];
	uint16	procs;
	uint16	pad;
	uint64	totalhigh;
	uint64	freehigh;
	uint32	mem_unit;
	char	reserved[4];
};
static_assert(sizeof(x86_sysinfo) == 112, "x86-64 struct sysinfo");

struct i386_sysinfo {
	int32	uptime;
	uint32	loads[3];
	uint32	ram[6];
	uint16	procs;
	uint16	pad;
	uint32	totalhigh;
	uint32	freehigh;
	uint32	mem_unit;
	char	reserved[8];
};
static_assert(sizeof(i386_sysinfo) == 64, "i386 struct sysinfo");

struct i386_sigaction {
	uint32	handler;
	uint32	flags;
	uint32	restorer;
	uint32	mask[2];
};

struct i386_old_sigaction {
	uint32	handler;
	uint32	mask;
	uint32	flags;
	uint32	restorer;
};

struct i386_stack {
	uint32	ss_sp;
	int32	ss_flags;
	uint32	ss_size;
};

struct i386_itimerval {
	i386_timeval	interval;
	i386_timeval	value;
};

struct i386_itimerspec {
	i386_timespec	interval;
	i386_timespec	value;
};

struct i386_sigevent {
	uint32	value;
	int32	signo;
	int32	notify;
	int32	rest[13];
};
static_assert(sizeof(i386_sigevent) == 64, "i386 struct sigevent");

struct x86_sigevent {
	uint64	value;
	int32	signo;
	int32	notify;
	int32	rest[12];
};
static_assert(sizeof(x86_sigevent) == 64, "x86-64 struct sigevent");

struct i386_msghdr {
	uint32	msg_name;
	uint32	msg_namelen;
	uint32	msg_iov;
	uint32	msg_iovlen;
	uint32	msg_control;
	uint32	msg_controllen;
	uint32	msg_flags;
};

static_assert(sizeof(i386_msghdr) == sizeof(((renguin_i386_call*)NULL)
	->narrow[0]), "renguin_i386_call::narrow holds an i386 msghdr");

struct x86_msghdr {
	uint64	msg_name;
	uint32	msg_namelen;
	uint32	pad1;
	uint64	msg_iov;
	uint64	msg_iovlen;
	uint64	msg_control;
	uint64	msg_controllen;
	uint32	msg_flags;
	uint32	pad2;
};

struct i386_mmsghdr {
	i386_msghdr	hdr;
	uint32		len;
};

struct x86_mmsghdr {
	x86_msghdr	hdr;
	uint32		len;
	uint32		pad;
};

struct i386_cmsghdr {
	uint32	cmsg_len;
	int32	cmsg_level;
	int32	cmsg_type;
};

struct x86_cmsghdr {
	uint64	cmsg_len;
	int32	cmsg_level;
	int32	cmsg_type;
};

#define I386_CMSG_ALIGN(length)	(((length) + 3) & ~(size_t)3)
#define X86_CMSG_ALIGN(length)	(((length) + 7) & ~(size_t)7)

struct i386_ipc64_perm {
	int32	key;
	uint32	uid, gid, cuid, cgid;
	uint16	mode, pad1;
	uint16	seq, pad2;
	uint32	unused1, unused2;
};
static_assert(sizeof(i386_ipc64_perm) == 36, "i386 ipc64_perm");

struct x86_ipc64_perm {
	int32	key;
	uint32	uid, gid, cuid, cgid;
	uint32	mode;
	uint16	seq, pad2;
	uint64	unused1, unused2;
};

struct i386_shmid64_ds {
	i386_ipc64_perm perm;
	uint32	segsz;
	uint32	atime, atime_high, dtime, dtime_high, ctime, ctime_high;
	int32	cpid, lpid;
	uint32	nattch, unused4, unused5;
};
static_assert(sizeof(i386_shmid64_ds) == 84, "i386 shmid64_ds");

struct x86_shmid64_ds {
	x86_ipc64_perm perm;
	uint64	segsz;
	int64	atime, dtime, ctime;
	int32	cpid, lpid;
	uint64	nattch, unused4, unused5;
};
static_assert(sizeof(x86_shmid64_ds) == 112, "x86-64 shmid64_ds");

struct i386_semid64_ds {
	i386_ipc64_perm perm;
	uint32	otime, otime_high, ctime, ctime_high;
	uint32	nsems, unused3, unused4;
};
static_assert(sizeof(i386_semid64_ds) == 64, "i386 semid64_ds");

struct x86_semid64_ds {
	x86_ipc64_perm perm;
	int64	otime;
	uint64	unused1;
	int64	ctime;
	uint64	unused2;
	uint64	nsems, unused3, unused4;
};
static_assert(sizeof(x86_semid64_ds) == 104, "x86-64 semid64_ds");

struct i386_msqid64_ds {
	i386_ipc64_perm perm;
	uint32	stime, stime_high, rtime, rtime_high, ctime, ctime_high;
	uint32	cbytes, qnum, qbytes;
	int32	lspid, lrpid;
	uint32	unused4, unused5;
};
static_assert(sizeof(i386_msqid64_ds) == 88, "i386 msqid64_ds");

struct x86_msqid64_ds {
	x86_ipc64_perm perm;
	int64	stime, rtime, ctime;
	uint64	cbytes, qnum, qbytes;
	int32	lspid, lrpid;
	uint64	unused4, unused5;
};
static_assert(sizeof(x86_msqid64_ds) == 120, "x86-64 msqid64_ds");

struct i386_sock_fprog {
	uint16	len;
	uint16	pad;
	uint32	filter;
};

struct x86_sock_fprog {
	uint16	len;
	uint16	pad[3];
	uint64	filter;
};

// Linux values the converters look at
#ifndef LX_EOVERFLOW
#	define LX_EOVERFLOW		75
#endif
#ifndef LX_EMSGSIZE
#	define LX_EMSGSIZE		90
#endif
#ifndef LX_ENOBUFS
#	define LX_ENOBUFS		105
#endif
#define I386_F_GETLK		5
#define I386_F_SETLK		6
#define I386_F_SETLKW		7
#define I386_F_GETLK64		12
#define I386_F_SETLK64		13
#define I386_F_SETLKW64		14
#define I386_F_OFD_GETLK	36
#define I386_F_OFD_SETLK	37
#define I386_F_OFD_SETLKW	38
#define I386_IPC_64			0x100
#define I386_IPC_RMID		0
#define I386_IPC_SET		1
#define I386_IPC_STAT		2
#define I386_IPC_INFO		3
#define I386_SHM_STAT		13
#define I386_SHM_INFO		14
#define I386_SHM_STAT_ANY	15
#define I386_SEM_STAT		18
#define I386_SEM_STAT_ANY	20
#define I386_MSG_STAT		11
#define I386_MSG_STAT_ANY	13
#define I386_GETALL			13
#define I386_SETALL			17
#define I386_SOL_SOCKET		1
#define I386_SO_RCVTIMEO	20
#define I386_SO_SNDTIMEO	21
#define I386_SCM_TIMESTAMP	29
#define I386_MSG_CTRUNC		0x08
#define I386_SCM_RIGHTS		1
#define I386_UIO_MAXIOV		1024
// review of #131 (b): the longest System V message an i386 program can
// pass (its 8-byte x86-64 type and text in half of the scratch area)
static const size_t kI386MessageMax = 64 * 1024 - 8;
#define I386_RLIM_INFINITY	0xffffffffu
#define I386_FUTEX_WAIT		0
#define I386_FUTEX_LOCK_PI	6
#define I386_FUTEX_WAIT_BITSET	9
#define I386_FUTEX_WAIT_REQUEUE_PI	11
#define I386_FUTEX_LOCK_PI2	13


// #pragma mark - helpers


//! scratch space at the top of the thread's area, for this call
static uint64
scratch(size_t size)
{
	return renguin_compat_scratch(size);
}


static bool
copy_in(void* to, uint64 from, size_t size)
{
	return renguin_copy_in(to, from, size) == B_OK;
}


static bool
copy_out(uint64 to, const void* from, size_t size)
{
	return renguin_copy_out(to, from, size) == B_OK;
}


/*!	Puts \a size bytes of \a data into scratch space; the address, or 0. */
static uint64
put(const void* data, size_t size)
{
	uint64 address = scratch(size);
	if (address == 0 || !copy_out(address, data, size))
		return 0;
	return address;
}


static void
timespec_to_x86(const i386_timespec& in, linux_timespec* out)
{
	out->tv_sec = in.tv_sec;
	out->tv_nsec = in.tv_nsec;
}


static void
timespec_to_i386(const linux_timespec& in, i386_timespec* out)
{
	out->tv_sec = (int32)in.tv_sec;
	out->tv_nsec = (int32)in.tv_nsec;
}


/*!	Replaces argument \a index, an i386 struct timespec (or an array of
	\a count) the call reads, by an x86-64 copy. With \a back, the user's
	address is kept (call->user[slot]) for converting the result back.
*/
static int64
timespec_in(renguin_i386_call* call, uint64 args[6], int index, int count,
	int slot)
{
	if (slot >= 0)
		call->user[slot] = args[index];
	if (args[index] == 0)
		return 0;
	i386_timespec in[2];
	linux_timespec out[2];
	if (!copy_in(in, args[index], count * sizeof(i386_timespec)))
		return -LX_EFAULT;
	for (int i = 0; i < count; i++)
		timespec_to_x86(in[i], &out[i]);
	args[index] = put(out, count * sizeof(linux_timespec));
	if (slot >= 0)
		call->scratch[slot] = args[index];
	return args[index] != 0 ? 0 : -LX_EFAULT;
}


/*!	Replaces argument \a index, an output buffer of \a size x86-64 bytes,
	by scratch space; the user's address goes to call->user[slot].
*/
static int64
out_buffer(renguin_i386_call* call, uint64 args[6], int index, size_t size,
	int slot)
{
	call->user[slot] = args[index];
	if (args[index] == 0)
		return 0;
	args[index] = scratch(size);
	call->scratch[slot] = args[index];
	if (args[index] == 0)
		return -LX_EFAULT;
	// the handler may read before it writes (sigaltstack's old value,
	// select's sets): a clean start
	static const uint8 kZero[256] = {};
	for (size_t done = 0; done < size; done += sizeof(kZero)) {
		size_t chunk = min_c(sizeof(kZero), size - done);
		if (!copy_out(args[index] + done, kZero, chunk))
			return -LX_EFAULT;
	}
	return 0;
}


/*!	Reads the x86-64 result in scratch slot \a slot. */
static bool
result_in(const renguin_i386_call* call, int slot, void* to, size_t size)
{
	return call->user[slot] != 0 && call->scratch[slot] != 0
		&& copy_in(to, call->scratch[slot], size);
}


static int64
timespec_out(const renguin_i386_call* call, int slot)
{
	linux_timespec value;
	if (!result_in(call, slot, &value, sizeof(value)))
		return 0;
	i386_timespec out;
	timespec_to_i386(value, &out);
	return copy_out(call->user[slot], &out, sizeof(out)) ? 0 : -LX_EFAULT;
}


static int64
timeval_out(const renguin_i386_call* call, int slot)
{
	linux_timeval value;
	if (!result_in(call, slot, &value, sizeof(value)))
		return 0;
	i386_timeval out = { (int32)value.tv_sec, (int32)value.tv_usec };
	return copy_out(call->user[slot], &out, sizeof(out)) ? 0 : -LX_EFAULT;
}


static int64
timeval_in(renguin_i386_call* call, uint64 args[6], int index, int count,
	int slot)
{
	if (slot >= 0)
		call->user[slot] = args[index];
	if (args[index] == 0)
		return 0;
	i386_timeval in[2];
	linux_timeval out[2];
	if (!copy_in(in, args[index], count * sizeof(i386_timeval)))
		return -LX_EFAULT;
	for (int i = 0; i < count; i++) {
		out[i].tv_sec = in[i].tv_sec;
		out[i].tv_usec = in[i].tv_usec;
	}
	args[index] = put(out, count * sizeof(linux_timeval));
	if (slot >= 0)
		call->scratch[slot] = args[index];
	return args[index] != 0 ? 0 : -LX_EFAULT;
}


// struct statx (the same on i386 and x86-64; fsops.cpp has it): its size
// and stx_ino's offset
static const size_t kStatxSize = 256;
static const size_t kStatxInodeOffset = 32;
static const size_t kStatxDevMajorOffset = 0x88;	// then stx_dev_minor


/*!	An inode number as an i386 program sees it (review of #133): one of
	Renguin's /proc and /sys nodes (63-bit path hashes, procfs.cpp's
	path_inode()) folded to 32 bits and never 0, if it is larger. An i386
	glibc's stat() and readdir() without _FILE_OFFSET_BITS=64 fail with
	EOVERFLOW on a larger one; Linux's /proc inode numbers fit 32 bits.
	64-bit programs keep the full numbers, which do not collide. PR 5
	(follow-up (a) of the #133 approval): only on \a device /proc or /sys
	(renguin_proc_device()); a real volume's numbers stay as the file
	system gives them, as on Linux (EOVERFLOW for a 32-bit stat(), the
	full number in stat64, statx and getdents64), so that two files there
	never share one.
*/
static uint64
i386_inode(uint64 device, uint64 inode)
{
	if (inode <= 0xffffffffULL || !renguin_proc_device(device))
		return inode;
	uint32 folded = (uint32)(inode ^ (inode >> 32));
	return folded != 0 ? folded : 1;
}


/*!	The device of the open file \a fd (a Linux descriptor of the current
	team), as Renguin's stat reports it, or ~0 if it cannot be read (no
	inode is folded then).
*/
static uint64
fd_device(int fd)
{
	struct stat st;
	if (renguin_proc_fstat(fd, &st)
		|| vfs_read_stat(fd, NULL, false, &st, false) == B_OK) {
		return (uint32)st.st_dev;
	}
	return ~(uint64)0;
}


/*!	Folds the inode numbers of the linux_dirent64 records in \a buffer
	(\a size bytes, as getdents64 returned them, from a directory on
	\a device) with i386_inode().
*/
static void
fold_dirent64_inodes(uint64 device, uint8* buffer, int64 size)
{
	for (int64 offset = 0;
			offset + (int64)offsetof(linux_dirent64, d_name) <= size;) {
		linux_dirent64* entry = (linux_dirent64*)(buffer + offset);
		if (entry->d_reclen < offsetof(linux_dirent64, d_name)
			|| offset + entry->d_reclen > size)
			break;
		entry->d_ino = i386_inode(device, entry->d_ino);
		offset += entry->d_reclen;
	}
}


static int64
stat64_out(const renguin_i386_call* call, int slot)
{
	linux_stat in;
	if (!result_in(call, slot, &in, sizeof(in)))
		return 0;
	i386_stat64 out;
	memset(&out, 0, sizeof(out));
	in.st_ino = i386_inode(in.st_dev, in.st_ino);
	out.st_dev = in.st_dev;
	out.__st_ino = (uint32)in.st_ino;
	out.st_mode = in.st_mode;
	out.st_nlink = (uint32)in.st_nlink;
	out.st_uid = in.st_uid;
	out.st_gid = in.st_gid;
	out.st_rdev = in.st_rdev;
	out.st_size = in.st_size;
	out.st_blksize = (uint32)in.st_blksize;
	out.st_blocks = in.st_blocks;
	out.st_atime_sec = (uint32)in.st_atime_sec;
	out.st_atime_nsec = (uint32)in.st_atime_nsec;
	out.st_mtime_sec = (uint32)in.st_mtime_sec;
	out.st_mtime_nsec = (uint32)in.st_mtime_nsec;
	out.st_ctime_sec = (uint32)in.st_ctime_sec;
	out.st_ctime_nsec = (uint32)in.st_ctime_nsec;
	out.st_ino = in.st_ino;
	return copy_out(call->user[slot], &out, sizeof(out)) ? 0 : -LX_EFAULT;
}


/*!	The old struct stat: values that do not fit are EOVERFLOW, as Linux's
	cp_compat_stat().
*/
static int64
stat_out(const renguin_i386_call* call, int slot)
{
	linux_stat in;
	if (!result_in(call, slot, &in, sizeof(in)))
		return 0;
	i386_stat out;
	memset(&out, 0, sizeof(out));
	in.st_ino = i386_inode(in.st_dev, in.st_ino);
	out.st_dev = (uint32)in.st_dev;
	out.st_ino = (uint32)in.st_ino;
	out.st_mode = (uint16)in.st_mode;
	out.st_nlink = (uint16)in.st_nlink;
	out.st_uid = (uint16)in.st_uid;
	out.st_gid = (uint16)in.st_gid;
	out.st_rdev = (uint32)in.st_rdev;
	out.st_size = (uint32)in.st_size;
	out.st_blksize = (uint32)in.st_blksize;
	out.st_blocks = (uint32)in.st_blocks;
	out.st_atime_sec = (uint32)in.st_atime_sec;
	out.st_atime_nsec = (uint32)in.st_atime_nsec;
	out.st_mtime_sec = (uint32)in.st_mtime_sec;
	out.st_mtime_nsec = (uint32)in.st_mtime_nsec;
	out.st_ctime_sec = (uint32)in.st_ctime_sec;
	out.st_ctime_nsec = (uint32)in.st_ctime_nsec;
	if (out.st_ino != in.st_ino || in.st_size > 0x7fffffff
		|| out.st_nlink != in.st_nlink || out.st_uid != in.st_uid
		|| out.st_gid != in.st_gid) {
		return -LX_EOVERFLOW;
	}
	return copy_out(call->user[slot], &out, sizeof(out)) ? 0 : -LX_EFAULT;
}


static int64
statfs_out(const renguin_i386_call* call, int slot, bool is64)
{
	x86_statfs in;
	if (!result_in(call, slot, &in, sizeof(in)))
		return 0;
	if (is64) {
		i386_statfs64 out;
		memset(&out, 0, sizeof(out));
		out.f_type = (uint32)in.f_type;
		out.f_bsize = (uint32)in.f_bsize;
		out.f_blocks = in.f_blocks;
		out.f_bfree = in.f_bfree;
		out.f_bavail = in.f_bavail;
		out.f_files = in.f_files;
		out.f_ffree = in.f_ffree;
		out.f_fsid[0] = in.f_fsid[0];
		out.f_fsid[1] = in.f_fsid[1];
		out.f_namelen = (uint32)in.f_namelen;
		out.f_frsize = (uint32)in.f_frsize;
		out.f_flags = (uint32)in.f_flags;
		return copy_out(call->user[slot], &out, sizeof(out)) ? 0 : -LX_EFAULT;
	}
	// as Linux's put_compat_statfs(): counts that do not fit are EOVERFLOW
	if ((in.f_blocks | in.f_bfree | in.f_bavail | in.f_bsize | in.f_frsize)
			> 0xffffffffULL
		|| ((in.f_files | in.f_ffree) > 0xffffffffULL
			&& in.f_files != ~0ULL && in.f_ffree != ~0ULL)) {
		return -LX_EOVERFLOW;
	}
	i386_statfs out;
	memset(&out, 0, sizeof(out));
	out.f_type = (uint32)in.f_type;
	out.f_bsize = (uint32)in.f_bsize;
	out.f_blocks = (uint32)in.f_blocks;
	out.f_bfree = (uint32)in.f_bfree;
	out.f_bavail = (uint32)in.f_bavail;
	out.f_files = (uint32)in.f_files;
	out.f_ffree = (uint32)in.f_ffree;
	out.f_fsid[0] = in.f_fsid[0];
	out.f_fsid[1] = in.f_fsid[1];
	out.f_namelen = (uint32)in.f_namelen;
	out.f_frsize = (uint32)in.f_frsize;
	out.f_flags = (uint32)in.f_flags;
	return copy_out(call->user[slot], &out, sizeof(out)) ? 0 : -LX_EFAULT;
}


static int64
rusage_out(const renguin_i386_call* call, int slot)
{
	x86_rusage in;
	if (!result_in(call, slot, &in, sizeof(in)))
		return 0;
	i386_rusage out;
	out.ru_utime.tv_sec = (int32)in.ru_utime.tv_sec;
	out.ru_utime.tv_usec = (int32)in.ru_utime.tv_usec;
	out.ru_stime.tv_sec = (int32)in.ru_stime.tv_sec;
	out.ru_stime.tv_usec = (int32)in.ru_stime.tv_usec;
	for (int i = 0; i < 14; i++)
		out.rest[i] = (int32)in.rest[i];
	return copy_out(call->user[slot], &out, sizeof(out)) ? 0 : -LX_EFAULT;
}


/*!	A 128-byte x86-64 siginfo as i386 (Linux's copy_siginfo_to_user32():
	the union's layout follows the signal and its code).
*/
void
renguin_siginfo_to_i386(const void* in, void* out)
{
	const uint8* from = (const uint8*)in;
	uint8* to = (uint8*)out;
	memset(to, 0, 128);
	memcpy(to, from, 12);			// signo, errno, code
	int32 signal, code;
	memcpy(&signal, from, 4);
	memcpy(&code, from + 8, 4);
	const uint8* union64 = from + 16;
	uint8* union32 = to + 12;
	if (code > 0 && signal == LX_SIGCHLD) {
		memcpy(union32, union64, 12);			// pid, uid, status
		int64 utime, stime;
		memcpy(&utime, union64 + 16, 8);
		memcpy(&stime, union64 + 24, 8);
		int32 value = (int32)utime;
		memcpy(union32 + 12, &value, 4);
		value = (int32)stime;
		memcpy(union32 + 16, &value, 4);
	} else if (code > 0 && (signal == LX_SIGSEGV || signal == LX_SIGBUS
			|| signal == LX_SIGILL || signal == LX_SIGFPE
			|| signal == LX_SIGTRAP)) {
		memcpy(union32, union64, 4);			// addr (low half)
	} else if (code > 0 && signal == LX_SIGIO) {
		memcpy(union32, union64, 4);			// band
		memcpy(union32 + 4, union64 + 8, 4);	// fd
	} else if (code > 0 && signal == LX_SIGSYS) {
		memcpy(union32, union64, 4);			// call_addr
		memcpy(union32 + 4, union64 + 8, 8);	// syscall, arch
	} else {
		// kill, sigqueue, timers: two ints, then the sigval
		memcpy(union32, union64, 8);
		memcpy(union32 + 8, union64 + 8, 4);
	}
}


/*!	An i386 siginfo a program queues (rt_sigqueueinfo): the kill/sigqueue
	layout, as Linux's copy_siginfo_from_user32() for a negative code.
*/
static void
siginfo_from_i386(const uint8* from, uint8* to)
{
	memset(to, 0, 128);
	memcpy(to, from, 12);
	memcpy(to + 16, from + 12, 8);
	uint32 value;
	memcpy(&value, from + 20, 4);
	uint64 wide = value;
	memcpy(to + 24, &wide, 8);
}


static int64
siginfo_out(const renguin_i386_call* call, int slot)
{
	uint8 in[128];
	if (!result_in(call, slot, in, sizeof(in)))
		return 0;
	uint8 out[128];
	renguin_siginfo_to_i386(in, out);
	return copy_out(call->user[slot], out, sizeof(out)) ? 0 : -LX_EFAULT;
}


/*!	Argument \a index, an array of \a count i386 iovecs, as an x86-64 one
	(at most UIO_MAXIOV entries; more is EINVAL in the handler, which gets
	the count unchanged).
*/
static int64
iovec_in(uint64 args[6], int index, uint64 count)
{
	if (count == 0 || count > I386_UIO_MAXIOV)
		return 0;
	i386_iovec* in = (i386_iovec*)malloc(count * sizeof(i386_iovec));
	linux_iovec* out = (linux_iovec*)malloc(count * sizeof(linux_iovec));
	MemoryDeleter inDeleter(in), outDeleter(out);
	if (in == NULL || out == NULL)
		return -LX_ENOMEM;
	if (!copy_in(in, args[index], count * sizeof(i386_iovec)))
		return -LX_EFAULT;
	for (uint64 i = 0; i < count; i++) {
		out[i].iov_base = in[i].iov_base;
		out[i].iov_len = in[i].iov_len;
	}
	args[index] = put(out, count * sizeof(linux_iovec));
	return args[index] != 0 ? 0 : -LX_EFAULT;
}


// #pragma mark - messages


/*!	The i386 control messages \a in (\a length bytes) as x86-64 ones in
	scratch space; *_length is their length.
*/
static int64
control_in(uint64 in, uint32 length, uint64* _out, uint64* _length)
{
	*_out = 0;
	*_length = 0;
	if (in == 0 || length == 0)
		return 0;
	if (length > 64 * 1024)
		return -LX_ENOBUFS;
	uint8* from = (uint8*)malloc(length);
	// each header grows by 4 bytes, each payload by up to 4 for alignment
	size_t capacity = length * 3 + 16;
	uint8* to = (uint8*)calloc(1, capacity);
	MemoryDeleter fromDeleter(from), toDeleter(to);
	if (from == NULL || to == NULL)
		return -LX_ENOMEM;
	if (!copy_in(from, in, length))
		return -LX_EFAULT;
	size_t offset = 0, used = 0;
	while (offset + sizeof(i386_cmsghdr) <= length) {
		i386_cmsghdr header;
		memcpy(&header, from + offset, sizeof(header));
		if (header.cmsg_len < sizeof(i386_cmsghdr)
			|| header.cmsg_len > length - offset) {
			return -LX_EINVAL;
		}
		size_t payload = header.cmsg_len - sizeof(i386_cmsghdr);
		if (used + X86_CMSG_ALIGN(sizeof(x86_cmsghdr) + payload) > capacity)
			return -LX_EINVAL;
		x86_cmsghdr wide = { sizeof(x86_cmsghdr) + payload, header.cmsg_level,
			header.cmsg_type };
		memcpy(to + used, &wide, sizeof(wide));
		memcpy(to + used + sizeof(wide), from + offset + sizeof(header),
			payload);
		used += X86_CMSG_ALIGN(sizeof(x86_cmsghdr) + payload);
		offset += I386_CMSG_ALIGN(header.cmsg_len);
	}
	if (used == 0)
		return 0;
	*_out = put(to, used);
	*_length = used;
	return *_out != 0 ? 0 : -LX_EFAULT;
}


/*!	The x86-64 control messages the kernel wrote (\a length bytes at
	\a in) into the program's i386 buffer \a out of \a userCapacity bytes.
	Returns the length written; *_truncated is set when some did not fit.
	Descriptors of an SCM_RIGHTS message that does not fit are closed, as
	Linux's scm_detach_fds_compat() never installs them.

	Review of #131, finding 1: every size is a size_t, and the buffer is
	only as large as what can be written: an i386 message is never longer
	than the x86-64 one it comes from (a 12-byte header instead of 16,
	4-byte instead of 8-byte alignment, a timeval of 8 bytes instead of
	16), so the converted messages take at most \a length bytes, whatever
	capacity the program claims (0xffffffff made "capacity + 1" 0 in 32
	bits: a 16-byte object the messages were written past).
*/
static uint32
control_out(uint64 in, uint64 length, uint64 out, uint32 userCapacity,
	bool* _truncated)
{
	*_truncated = false;
	if (in == 0 || length == 0)
		return 0;
	if (length > 128 * 1024)
		length = 128 * 1024;
	const size_t capacity = min_c((size_t)userCapacity, (size_t)length);
	uint8* from = (uint8*)malloc(length);
	uint8* to = (uint8*)calloc(1, capacity + 1);
	MemoryDeleter fromDeleter(from), toDeleter(to);
	if (from == NULL || to == NULL || !copy_in(from, in, length)) {
		*_truncated = true;
		return 0;
	}
	uint64 offset = 0;
	size_t used = 0;
	while (offset + sizeof(x86_cmsghdr) <= length) {
		x86_cmsghdr header;
		memcpy(&header, from + offset, sizeof(header));
		if (header.cmsg_len < sizeof(x86_cmsghdr)
			|| header.cmsg_len > length - offset) {
			break;
		}
		size_t payload = header.cmsg_len - sizeof(x86_cmsghdr);
		const uint8* data = from + offset + sizeof(header);
		uint8 converted[sizeof(i386_timeval)];
		if (header.cmsg_level == I386_SOL_SOCKET
			&& header.cmsg_type == I386_SCM_TIMESTAMP
			&& payload == sizeof(linux_timeval)) {
			linux_timeval value;
			memcpy(&value, data, sizeof(value));
			i386_timeval narrow = { (int32)value.tv_sec,
				(int32)value.tv_usec };
			memcpy(converted, &narrow, sizeof(narrow));
			data = converted;
			payload = sizeof(narrow);
		}
		size_t fits = payload;
		if (used + sizeof(i386_cmsghdr) + payload > capacity) {
			*_truncated = true;
			fits = used + sizeof(i386_cmsghdr) < capacity
				? capacity - used - sizeof(i386_cmsghdr) : 0;
			if (header.cmsg_level == I386_SOL_SOCKET
				&& header.cmsg_type == I386_SCM_RIGHTS)
				fits &= ~(size_t)3;
		}
		if (header.cmsg_level == I386_SOL_SOCKET
			&& header.cmsg_type == I386_SCM_RIGHTS) {
			for (size_t i = fits; i + 4 <= payload; i += 4) {
				int32 fd;
				memcpy(&fd, data + i, 4);
				renguin_sys_close(fd);
			}
		}
		if (used + sizeof(i386_cmsghdr) <= capacity
			&& (fits > 0 || payload == 0)) {
			i386_cmsghdr narrow = { (uint32)(sizeof(i386_cmsghdr) + fits),
				header.cmsg_level, header.cmsg_type };
			memcpy(to + used, &narrow, sizeof(narrow));
			memcpy(to + used + sizeof(narrow), data, fits);
			used += sizeof(narrow) + fits;
			if (!*_truncated)
				used = min_c(I386_CMSG_ALIGN(used), capacity);
		}
		offset += X86_CMSG_ALIGN(header.cmsg_len);
		if (*_truncated) {
			// the rest is lost; close any descriptors in it
			while (offset + sizeof(x86_cmsghdr) <= length) {
				memcpy(&header, from + offset, sizeof(header));
				if (header.cmsg_len < sizeof(x86_cmsghdr)
					|| header.cmsg_len > length - offset)
					break;
				if (header.cmsg_level == I386_SOL_SOCKET
					&& header.cmsg_type == I386_SCM_RIGHTS) {
					for (size_t i = sizeof(x86_cmsghdr);
							i + 4 <= header.cmsg_len; i += 4) {
						int32 fd;
						memcpy(&fd, from + offset + i, 4);
						renguin_sys_close(fd);
					}
				}
				offset += X86_CMSG_ALIGN(header.cmsg_len);
			}
			break;
		}
	}
	if (used > 0 && !copy_out(out, to, used))
		return 0;
	return (uint32)used;
}


/*!	One i386 msghdr at \a in as an x86-64 one in scratch space (its iovec
	array and, for sending, its control messages converted; for receiving,
	scratch space for the x86-64 control messages).
*/
static int64
msghdr_in(uint64 in, bool receive, i386_msghdr* _narrow, uint64* _wide)
{
	i386_msghdr narrow;
	if (!copy_in(&narrow, in, sizeof(narrow)))
		return -LX_EFAULT;
	*_narrow = narrow;
	x86_msghdr wide;
	memset(&wide, 0, sizeof(wide));
	wide.msg_name = narrow.msg_name;
	wide.msg_namelen = narrow.msg_namelen;
	wide.msg_iovlen = narrow.msg_iovlen;
	wide.msg_flags = narrow.msg_flags;
	if (narrow.msg_iovlen > I386_UIO_MAXIOV)
		return -LX_EMSGSIZE;
	if (narrow.msg_iovlen > 0) {
		uint64 vector[6] = { 0, narrow.msg_iov };
		int64 status = iovec_in(vector, 1, narrow.msg_iovlen);
		if (status != 0)
			return status;
		wide.msg_iov = vector[1];
	}
	if (receive) {
		if (narrow.msg_control != 0 && narrow.msg_controllen > 0) {
			// the x86-64 messages are larger: room for twice as much,
			// and a header's growth per descriptor message
			uint64 size = min_c((uint64)narrow.msg_controllen * 2 + 64,
				(uint64)32 * 1024);
			wide.msg_control = scratch(size);
			if (wide.msg_control == 0)
				return -LX_EFAULT;
			wide.msg_controllen = size;
		}
	} else {
		int64 status = control_in(narrow.msg_control, narrow.msg_controllen,
			&wide.msg_control, &wide.msg_controllen);
		if (status != 0)
			return status;
	}
	*_wide = put(&wide, sizeof(wide));
	return *_wide != 0 ? 0 : -LX_EFAULT;
}


/*!	After a receive: the x86-64 msghdr at \a wideAddress back into the
	program's i386 one at \a out.
*/
static int64
msghdr_out(uint64 wideAddress, const i386_msghdr& narrow, uint64 out)
{
	x86_msghdr wide;
	if (!copy_in(&wide, wideAddress, sizeof(wide)))
		return -LX_EFAULT;
	i386_msghdr back = narrow;
	back.msg_namelen = wide.msg_namelen;
	back.msg_flags = wide.msg_flags;
	bool truncated = false;
	back.msg_controllen = control_out(wide.msg_control, wide.msg_controllen,
		narrow.msg_control, narrow.msg_controllen, &truncated);
	if (truncated)
		back.msg_flags |= I386_MSG_CTRUNC;
	return copy_out(out, &back, sizeof(back)) ? 0 : -LX_EFAULT;
}


// #pragma mark - System V IPC


static void
perm_to_i386(const x86_ipc64_perm& in, i386_ipc64_perm* out)
{
	memset(out, 0, sizeof(*out));
	out->key = in.key;
	out->uid = in.uid;
	out->gid = in.gid;
	out->cuid = in.cuid;
	out->cgid = in.cgid;
	out->mode = (uint16)in.mode;
	out->seq = in.seq;
}


static void
perm_from_i386(const i386_ipc64_perm& in, x86_ipc64_perm* out)
{
	memset(out, 0, sizeof(*out));
	out->key = in.key;
	out->uid = in.uid;
	out->gid = in.gid;
	out->cuid = in.cuid;
	out->cgid = in.cgid;
	out->mode = in.mode;
	out->seq = in.seq;
}


enum {
	IPC_SHM, IPC_SEM, IPC_MSG
};


static size_t
ipc_wide_size(int which)
{
	return which == IPC_SHM ? sizeof(x86_shmid64_ds)
		: which == IPC_SEM ? sizeof(x86_semid64_ds) : sizeof(x86_msqid64_ds);
}


static bool
ipc_is_stat(int which, int command)
{
	if (command == I386_IPC_STAT)
		return true;
	switch (which) {
		case IPC_SHM:
			return command == I386_SHM_STAT || command == I386_SHM_STAT_ANY;
		case IPC_SEM:
			return command == I386_SEM_STAT || command == I386_SEM_STAT_ANY;
		default:
			return command == I386_MSG_STAT || command == I386_MSG_STAT_ANY;
	}
}


/*!	The *ctl calls' buffers: IPC_SET's input converted, the *_STAT
	commands' output and shm's IPC_INFO/SHM_INFO (which hold longs) given
	scratch space. semctl's and msgctl's info structures hold ints only and
	pass through, as do GETALL/SETALL's arrays of unsigned shorts.
*/
static int64
ipc_ctl_prepare(renguin_i386_call* call, int which, uint64* command,
	uint64* buffer)
{
	// IPC_64 says "the 64-bit-time layouts", the only ones Renguin knows
	*command &= ~(uint64)I386_IPC_64;
	int cmd = (int)*command;
	call->aux[0] = which;
	call->aux[1] = cmd;
	if (*buffer == 0)
		return 0;
	if (cmd == I386_IPC_SET) {
		uint8 in[sizeof(i386_msqid64_ds)];
		uint8 out[sizeof(x86_msqid64_ds)];
		memset(out, 0, sizeof(out));
		size_t inSize = which == IPC_SHM ? sizeof(i386_shmid64_ds)
			: which == IPC_SEM ? sizeof(i386_semid64_ds)
			: sizeof(i386_msqid64_ds);
		if (!copy_in(in, *buffer, inSize))
			return -LX_EFAULT;
		perm_from_i386(*(i386_ipc64_perm*)in, (x86_ipc64_perm*)out);
		if (which == IPC_MSG) {
			((x86_msqid64_ds*)out)->qbytes = ((i386_msqid64_ds*)in)->qbytes;
		}
		*buffer = put(out, ipc_wide_size(which));
		return *buffer != 0 ? 0 : -LX_EFAULT;
	}
	if (ipc_is_stat(which, cmd)) {
		uint64 args[6] = { *buffer };
		int64 status = out_buffer(call, args, 0, ipc_wide_size(which), 0);
		*buffer = args[0];
		return status;
	}
	if (which == IPC_SHM && (cmd == I386_IPC_INFO || cmd == I386_SHM_INFO)) {
		uint64 args[6] = { *buffer };
		int64 status = out_buffer(call, args, 0, 9 * sizeof(uint64), 0);
		*buffer = args[0];
		return status;
	}
	return 0;
}


static int64
ipc_ctl_finish(const renguin_i386_call* call)
{
	int which = (int)call->aux[0];
	int cmd = (int)call->aux[1];
	if (which == IPC_SHM && (cmd == I386_IPC_INFO || cmd == I386_SHM_INFO)) {
		uint64 in[9];
		if (!result_in(call, 0, in, sizeof(in)))
			return 0;
		uint32 out[9];
		size_t size;
		if (cmd == I386_IPC_INFO) {
			// shmmax, shmmin, shmmni, shmseg, shmall, unused 4
			for (int i = 0; i < 9; i++)
				out[i] = in[i] > 0xffffffffULL ? 0xffffffffu : (uint32)in[i];
			size = 9 * sizeof(uint32);
		} else {
			// int used_ids; then shm_tot, rss, swp, attempts, successes
			const uint8* bytes = (const uint8*)in;
			memcpy(&out[0], bytes, 4);
			for (int i = 0; i < 5; i++) {
				uint64 value;
				memcpy(&value, bytes + 8 + i * 8, 8);
				out[1 + i] = (uint32)value;
			}
			size = 6 * sizeof(uint32);
		}
		return copy_out(call->user[0], out, size) ? 0 : -LX_EFAULT;
	}
	if (!ipc_is_stat(which, cmd))
		return 0;
	uint8 in[sizeof(x86_msqid64_ds)];
	if (!result_in(call, 0, in, ipc_wide_size(which)))
		return 0;
	switch (which) {
		case IPC_SHM:
		{
			const x86_shmid64_ds& wide = *(const x86_shmid64_ds*)in;
			i386_shmid64_ds out;
			memset(&out, 0, sizeof(out));
			perm_to_i386(wide.perm, &out.perm);
			out.segsz = (uint32)wide.segsz;
			out.atime = (uint32)wide.atime;
			out.atime_high = (uint32)((uint64)wide.atime >> 32);
			out.dtime = (uint32)wide.dtime;
			out.dtime_high = (uint32)((uint64)wide.dtime >> 32);
			out.ctime = (uint32)wide.ctime;
			out.ctime_high = (uint32)((uint64)wide.ctime >> 32);
			out.cpid = wide.cpid;
			out.lpid = wide.lpid;
			out.nattch = (uint32)wide.nattch;
			return copy_out(call->user[0], &out, sizeof(out)) ? 0
				: -LX_EFAULT;
		}
		case IPC_SEM:
		{
			const x86_semid64_ds& wide = *(const x86_semid64_ds*)in;
			i386_semid64_ds out;
			memset(&out, 0, sizeof(out));
			perm_to_i386(wide.perm, &out.perm);
			out.otime = (uint32)wide.otime;
			out.otime_high = (uint32)((uint64)wide.otime >> 32);
			out.ctime = (uint32)wide.ctime;
			out.ctime_high = (uint32)((uint64)wide.ctime >> 32);
			out.nsems = (uint32)wide.nsems;
			return copy_out(call->user[0], &out, sizeof(out)) ? 0
				: -LX_EFAULT;
		}
		default:
		{
			const x86_msqid64_ds& wide = *(const x86_msqid64_ds*)in;
			i386_msqid64_ds out;
			memset(&out, 0, sizeof(out));
			perm_to_i386(wide.perm, &out.perm);
			out.stime = (uint32)wide.stime;
			out.stime_high = (uint32)((uint64)wide.stime >> 32);
			out.rtime = (uint32)wide.rtime;
			out.rtime_high = (uint32)((uint64)wide.rtime >> 32);
			out.ctime = (uint32)wide.ctime;
			out.ctime_high = (uint32)((uint64)wide.ctime >> 32);
			out.cbytes = (uint32)wide.cbytes;
			out.qnum = (uint32)wide.qnum;
			out.qbytes = (uint32)wide.qbytes;
			out.lspid = wide.lspid;
			out.lrpid = wide.lrpid;
			return copy_out(call->user[0], &out, sizeof(out)) ? 0
				: -LX_EFAULT;
		}
	}
}


// #pragma mark - prepare and finish


/*!	See the file comment. Returns true when the x86-64 handler is to run
	with \a args; otherwise *_result is the call's result.
*/
bool
renguin_i386_prepare(renguin_i386_call* call, uint64 args[6],
	int64* _result)
{
	int64 status = 0;
	switch (call->kind) {
		case RENGUIN_I386_NONE:
			return true;

		case RENGUIN_I386_STAT64:		// (path or fd, stat64*)
			status = out_buffer(call, args, 1, sizeof(linux_stat), 0);
			break;
		case RENGUIN_I386_FSTATAT64:	// (dirfd, path, stat64*, flags)
		case RENGUIN_I386_OLDSTAT:		// (path or fd, stat*)
			status = out_buffer(call, args,
				call->kind == RENGUIN_I386_FSTATAT64 ? 2 : 1,
				sizeof(linux_stat), 0);
			break;
		case RENGUIN_I386_STATFS:		// (path or fd, statfs*)
		case RENGUIN_I386_STATFS64:		// (path or fd, statfs64*)
			status = out_buffer(call, args, 1, sizeof(x86_statfs), 0);
			break;

		case RENGUIN_I386_IOVEC:		// (fd, iov, count, ...)
			status = iovec_in(args, 1, args[2]);
			break;

		case RENGUIN_I386_TIME:			// (time_t*)
			call->user[0] = args[0];
			args[0] = 0;
			break;
		case RENGUIN_I386_GETTIMEOFDAY:	// (timeval*, timezone*)
			status = out_buffer(call, args, 0, sizeof(linux_timeval), 0);
			break;
		case RENGUIN_I386_TIMESPEC_OUT1:	// clock_gettime, clock_getres,
											// sched_rr_get_interval
			status = out_buffer(call, args, 1, sizeof(linux_timespec), 0);
			break;
		case RENGUIN_I386_NANOSLEEP:	// (request, remain)
			status = timespec_in(call, args, 0, 1, -1);
			if (status == 0)
				status = out_buffer(call, args, 1, sizeof(linux_timespec), 0);
			break;
		case RENGUIN_I386_CLOCK_NANOSLEEP:	// (clock, flags, request, remain)
			status = timespec_in(call, args, 2, 1, -1);
			if (status == 0)
				status = out_buffer(call, args, 3, sizeof(linux_timespec), 0);
			break;
		case RENGUIN_I386_UTIME:		// (path, utimbuf*: two longs)
		{
			if (args[1] == 0)
				break;
			int32 in[2];
			if (!copy_in(in, args[1], sizeof(in))) {
				status = -LX_EFAULT;
				break;
			}
			int64 out[2] = { in[0], in[1] };
			args[1] = put(out, sizeof(out));
			status = args[1] != 0 ? 0 : -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_UTIMES:		// (path, timeval[2])
			status = timeval_in(call, args, 1, 2, -1);
			break;
		case RENGUIN_I386_FUTIMESAT:	// (dirfd, path, timeval[2])
			status = timeval_in(call, args, 2, 2, -1);
			break;
		case RENGUIN_I386_UTIMENSAT:	// (dirfd, path, timespec[2], flags)
			status = timespec_in(call, args, 2, 2, -1);
			break;
		case RENGUIN_I386_TIMES:		// (tms*)
			status = out_buffer(call, args, 0, 4 * sizeof(int64), 0);
			break;
		case RENGUIN_I386_RUSAGE1:		// getrusage(who, rusage*)
			status = out_buffer(call, args, 1, sizeof(x86_rusage), 0);
			break;
		case RENGUIN_I386_WAIT4:		// (pid, status*, options, rusage*)
			status = out_buffer(call, args, 3, sizeof(x86_rusage), 0);
			break;
		case RENGUIN_I386_WAITID:		// (type, id, siginfo*, options,
										// rusage*)
			status = out_buffer(call, args, 2, 128, 0);
			if (status == 0)
				status = out_buffer(call, args, 4, sizeof(x86_rusage), 1);
			break;
		case RENGUIN_I386_SYSINFO:
			status = out_buffer(call, args, 0, sizeof(x86_sysinfo), 0);
			break;
		case RENGUIN_I386_GETRLIMIT:	// ugetrlimit, old getrlimit, as
		case RENGUIN_I386_OLD_GETRLIMIT:	// prlimit64(0, resource, 0, old)
			status = out_buffer(call, args, 3, sizeof(linux_rlimit), 0);
			break;
		case RENGUIN_I386_SETRLIMIT:	// (resource, rlimit*)
		{
			uint32 in[2];
			if (!copy_in(in, args[1], sizeof(in))) {
				status = -LX_EFAULT;
				break;
			}
			linux_rlimit out = {
				in[0] == I386_RLIM_INFINITY ? ~0ULL : in[0],
				in[1] == I386_RLIM_INFINITY ? ~0ULL : in[1] };
			args[1] = put(&out, sizeof(out));
			status = args[1] != 0 ? 0 : -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_SETITIMER:	// (which, new, old)
			status = timeval_in(call, args, 1, 2, -1);
			if (status == 0) {
				status = out_buffer(call, args, 2, 2 * sizeof(linux_timeval),
					0);
			}
			break;
		case RENGUIN_I386_GETITIMER:	// (which, value)
			status = out_buffer(call, args, 1, 2 * sizeof(linux_timeval), 0);
			break;
		case RENGUIN_I386_SELECT:		// (n, in, out, except, timeval*)
			status = timeval_in(call, args, 4, 1, 0);
			break;
		case RENGUIN_I386_PSELECT6:		// (n, in, out, except, timespec*,
		case RENGUIN_I386_PSELECT6_64:	// { sigset*, size }*)
		{
			if (call->kind == RENGUIN_I386_PSELECT6)
				status = timespec_in(call, args, 4, 1, 0);
			if (status != 0 || args[5] == 0)
				break;
			uint32 in[2];
			if (!copy_in(in, args[5], sizeof(in))) {
				status = -LX_EFAULT;
				break;
			}
			uint64 out[2] = { in[0], in[1] };
			args[5] = put(out, sizeof(out));
			status = args[5] != 0 ? 0 : -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_PPOLL:		// (fds, n, timespec*, sigset*, size)
			status = timespec_in(call, args, 2, 1, 0);
			break;
		case RENGUIN_I386_SEMTIMEDOP:	// (id, operations, count, timeout)
			status = timespec_in(call, args, 3, 1, -1);
			break;
		case RENGUIN_I386_FUTEX:		// (addr, op, val, timeout or val2,
		{								// addr2, val3)
			int command = (int)(args[1] & 0x7f);
			if (command == I386_FUTEX_WAIT || command == I386_FUTEX_LOCK_PI
				|| command == I386_FUTEX_WAIT_BITSET
				|| command == I386_FUTEX_WAIT_REQUEUE_PI
				|| command == I386_FUTEX_LOCK_PI2) {
				status = timespec_in(call, args, 3, 1, -1);
			}
			break;
		}

		case RENGUIN_I386_RT_SIGACTION:	// (signal, new, old, size)
		{
			if (args[1] != 0) {
				i386_sigaction in;
				if (!copy_in(&in, args[1], sizeof(in))) {
					status = -LX_EFAULT;
					break;
				}
				renguin_sigaction out = { in.handler, in.flags, in.restorer,
					in.mask[0] | (uint64)in.mask[1] << 32 };
				args[1] = put(&out, sizeof(out));
				if (args[1] == 0) {
					status = -LX_EFAULT;
					break;
				}
			}
			status = out_buffer(call, args, 2, sizeof(renguin_sigaction), 0);
			break;
		}
		case RENGUIN_I386_SIGACTION:	// (signal, new, old): old layout
		{
			if (args[1] != 0) {
				i386_old_sigaction in;
				if (!copy_in(&in, args[1], sizeof(in))) {
					status = -LX_EFAULT;
					break;
				}
				renguin_sigaction out = { in.handler, in.flags, in.restorer,
					in.mask };
				args[1] = put(&out, sizeof(out));
				if (args[1] == 0) {
					status = -LX_EFAULT;
					break;
				}
			}
			status = out_buffer(call, args, 2, sizeof(renguin_sigaction), 0);
			args[3] = sizeof(uint64);
			break;
		}
		case RENGUIN_I386_SIGPROCMASK:	// (how, old_sigset_t*, old*)
		{
			if (args[1] != 0) {
				uint32 in;
				if (!copy_in(&in, args[1], sizeof(in))) {
					status = -LX_EFAULT;
					break;
				}
				// the old call changes only the first 32 signals
				uint64 out = in;
				if (args[0] == 2) {		// SIG_SETMASK: keep the upper half
					uint64 current = 0;
					uint64 query = scratch(sizeof(uint64));
					if (query == 0 || renguin_sys_rt_sigprocmask(0, 0, query,
							sizeof(uint64)) != 0
						|| !copy_in(&current, query, sizeof(current))) {
						status = -LX_EFAULT;
						break;
					}
					out |= current & 0xffffffff00000000ULL;
				}
				args[1] = put(&out, sizeof(out));
				if (args[1] == 0) {
					status = -LX_EFAULT;
					break;
				}
			}
			status = out_buffer(call, args, 2, sizeof(uint64), 0);
			args[3] = sizeof(uint64);
			break;
		}
		case RENGUIN_I386_SIGPENDING:	// (old_sigset_t*)
			status = out_buffer(call, args, 0, sizeof(uint64), 0);
			args[1] = sizeof(uint64);
			break;
		case RENGUIN_I386_SIGSUSPEND:	// (old_sigset_t mask): a value
		{
			uint64 mask = (uint32)args[0];
			args[0] = put(&mask, sizeof(mask));
			args[1] = sizeof(uint64);
			status = args[0] != 0 ? 0 : -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_SIGALTSTACK:	// (new, old)
		{
			if (args[0] != 0) {
				i386_stack in;
				if (!copy_in(&in, args[0], sizeof(in))) {
					status = -LX_EFAULT;
					break;
				}
				linux_stack out = { in.ss_sp, in.ss_flags, 0, in.ss_size };
				args[0] = put(&out, sizeof(out));
				if (args[0] == 0) {
					status = -LX_EFAULT;
					break;
				}
			}
			status = out_buffer(call, args, 1, sizeof(linux_stack), 0);
			break;
		}
		case RENGUIN_I386_SIGTIMEDWAIT:		// (set, info, timespec, size)
			status = timespec_in(call, args, 2, 1, -1);
			// fall through
		case RENGUIN_I386_SIGTIMEDWAIT64:
			if (status == 0)
				status = out_buffer(call, args, 1, 128, 0);
			break;
		case RENGUIN_I386_SIGQUEUEINFO:		// (pid, signal, info)
		case RENGUIN_I386_TGSIGQUEUEINFO:	// (tgid, tid, signal, info)
		{
			int index = call->kind == RENGUIN_I386_SIGQUEUEINFO ? 2 : 3;
			uint8 in[128], out[128];
			if (!copy_in(in, args[index], sizeof(in))) {
				status = -LX_EFAULT;
				break;
			}
			siginfo_from_i386(in, out);
			args[index] = put(out, sizeof(out));
			status = args[index] != 0 ? 0 : -LX_EFAULT;
			break;
		}

		case RENGUIN_I386_TIMER_CREATE:	// (clock, sigevent*, id*)
		{
			if (args[1] == 0)
				break;
			i386_sigevent in;
			if (!copy_in(&in, args[1], sizeof(in))) {
				status = -LX_EFAULT;
				break;
			}
			x86_sigevent out;
			memset(&out, 0, sizeof(out));
			out.value = in.value;
			out.signo = in.signo;
			out.notify = in.notify;
			out.rest[0] = in.rest[0];		// the thread ID
			args[1] = put(&out, sizeof(out));
			status = args[1] != 0 ? 0 : -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_TIMER_SETTIME:	// (id, flags, new, old)
			status = timespec_in(call, args, 2, 2, -1);
			if (status == 0) {
				status = out_buffer(call, args, 3, 2 * sizeof(linux_timespec),
					0);
			}
			break;
		case RENGUIN_I386_TIMER_GETTIME:	// (id, value)
			status = out_buffer(call, args, 1, 2 * sizeof(linux_timespec), 0);
			break;

		case RENGUIN_I386_SENDFILE:		// (out, in, off_t*, count)
		{
			call->user[0] = args[2];
			if (args[2] == 0)
				break;
			int32 in;
			if (!copy_in(&in, args[2], sizeof(in))) {
				status = -LX_EFAULT;
				break;
			}
			int64 out = in;
			args[2] = put(&out, sizeof(out));
			call->scratch[0] = args[2];
			status = args[2] != 0 ? 0 : -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_GETDENTS:		// (fd, dirent*, count)
		{
			call->user[0] = args[1];
			call->aux[1] = args[0];		// the directory, for its device
			// an i386 record (10 + name + 2, 4-aligned) is never longer
			// than the x86-64 one (19 + name + 1, 8-aligned), so whatever
			// getdents64 returns in the program's size fits converted, and
			// the directory position stays right
			uint64 size = min_c(args[2], (uint64)32 * 1024);
			call->aux[0] = (uint32)size;
			args[1] = scratch(size);
			call->scratch[0] = args[1];
			args[2] = size;
			status = args[1] != 0 ? 0 : -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_GETDENTS64:	// (fd, dirent64*, count)
		{
			// the same layout, read into the scratch area so that the
			// inode numbers can be folded (review of #133) before the
			// program sees them; at most 32 KiB per call, as getdents
			call->user[0] = args[1];
			call->aux[1] = args[0];		// the directory, for its device
			uint64 size = min_c(args[2], (uint64)32 * 1024);
			args[1] = scratch(size);
			call->scratch[0] = args[1];
			args[2] = size;
			status = args[1] != 0 ? 0 : -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_STATX:		// (dirfd, path, flags, mask, statx*)
			// the same layout; the inode number is folded (review of #133)
			status = out_buffer(call, args, 4, kStatxSize, 0);
			break;
		case RENGUIN_I386_FCNTL:		// (fd, command, arg): fcntl
		case RENGUIN_I386_FCNTL64:		// and fcntl64
		{
			// as Linux's compat fcntl and fcntl64: F_GETLK/SETLK/SETLKW
			// take the i386 struct flock (32-bit offsets) from both; the
			// 64-bit and OFD locks take struct flock64, from fcntl64 only
			int command = (int)args[1];
			bool narrow = command == I386_F_GETLK || command == I386_F_SETLK
				|| command == I386_F_SETLKW;
			bool wide = command == I386_F_GETLK64 || command == I386_F_SETLK64
				|| command == I386_F_SETLKW64 || command == I386_F_OFD_GETLK
				|| command == I386_F_OFD_SETLK
				|| command == I386_F_OFD_SETLKW;
			if (wide && call->kind == RENGUIN_I386_FCNTL) {
				status = -LX_EINVAL;
				break;
			}
			if (!narrow && !wide)
				break;
			if (command >= I386_F_GETLK64 && command <= I386_F_SETLKW64)
				args[1] = command - I386_F_GETLK64 + I386_F_GETLK;
			call->user[0] = args[2];
			call->aux[0] = narrow ? 1 : 2;
			linux_flock out;
			memset(&out, 0, sizeof(out));
			if (narrow) {
				i386_flock in;
				if (!copy_in(&in, args[2], sizeof(in))) {
					status = -LX_EFAULT;
					break;
				}
				out.l_type = in.l_type;
				out.l_whence = in.l_whence;
				out.l_start = in.l_start;
				out.l_len = in.l_len;
				out.l_pid = in.l_pid;
			} else {
				i386_flock64 in;
				if (!copy_in(&in, args[2], sizeof(in))) {
					status = -LX_EFAULT;
					break;
				}
				out.l_type = in.l_type;
				out.l_whence = in.l_whence;
				out.l_start = in.l_start;
				out.l_len = in.l_len;
				out.l_pid = in.l_pid;
			}
			args[2] = put(&out, sizeof(out));
			call->scratch[0] = args[2];
			status = args[2] != 0 ? 0 : -LX_EFAULT;
			break;
		}

		case RENGUIN_I386_SENDMSG:		// (fd, msghdr*, flags)
		case RENGUIN_I386_RECVMSG:
		{
			i386_msghdr narrow;
			uint64 wide;
			call->user[0] = args[1];
			status = msghdr_in(args[1], call->kind == RENGUIN_I386_RECVMSG,
				&narrow, &wide);
			if (status != 0)
				break;
			memcpy(call->narrow[0], &narrow, sizeof(narrow));
			call->scratch[0] = wide;
			args[1] = wide;
			call->nested_ok = true;
			break;
		}
		case RENGUIN_I386_SENDMMSG:		// (fd, mmsghdr*, count, flags,
		case RENGUIN_I386_RECVMMSG:		// timeout)
		case RENGUIN_I386_RECVMMSG64:
		{
			bool receive = call->kind != RENGUIN_I386_SENDMMSG;
			uint32 count = (uint32)args[2];
			if (count > I386_UIO_MAXIOV)
				count = I386_UIO_MAXIOV;
			// at most 8 converted per call: each message's iovec and
			// control space come from the same scratch area (a short
			// count, which the callers of sendmmsg/recvmmsg handle)
			if (count > 8)
				count = 8;
			args[2] = count;
			call->user[0] = args[1];
			call->aux[0] = count;
			if (call->kind == RENGUIN_I386_RECVMMSG)
				status = timespec_in(call, args, 4, 1, 1);
			if (status != 0 || count == 0)
				break;
			x86_mmsghdr wide[8];
			memset(wide, 0, sizeof(wide));
			for (uint32 i = 0; i < count && status == 0; i++) {
				i386_msghdr narrow;
				uint64 one;
				status = msghdr_in(args[1] + i * sizeof(i386_mmsghdr),
					receive, &narrow, &one);
				if (status == 0 && !copy_in(&wide[i].hdr, one,
						sizeof(x86_msghdr)))
					status = -LX_EFAULT;
				// review of #131, finding 1: the finish uses the msghdr
				// read here, never one read again from the program's
				// memory (another thread may have changed it)
				memcpy(call->narrow[i], &narrow, sizeof(narrow));
			}
			if (status != 0)
				break;
			args[1] = put(wide, count * sizeof(x86_mmsghdr));
			call->scratch[0] = args[1];
			call->nested_ok = true;
			status = args[1] != 0 ? 0 : -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_SETSOCKOPT:	// (fd, level, option, value, size)
		case RENGUIN_I386_GETSOCKOPT:	// (fd, level, option, value, size*)
		{
			if ((int)args[1] != I386_SOL_SOCKET
				|| ((int)args[2] != I386_SO_RCVTIMEO
					&& (int)args[2] != I386_SO_SNDTIMEO)) {
				break;
			}
			if (call->kind == RENGUIN_I386_SETSOCKOPT) {
				if (args[4] < sizeof(i386_timeval)) {
					status = -LX_EINVAL;
					break;
				}
				status = timeval_in(call, args, 3, 1, -1);
				args[4] = sizeof(linux_timeval);
				break;
			}
			uint32 size;
			if (!copy_in(&size, args[4], sizeof(size))) {
				status = -LX_EFAULT;
				break;
			}
			if (size < sizeof(i386_timeval)) {
				status = -LX_EINVAL;
				break;
			}
			call->user[1] = args[4];
			status = out_buffer(call, args, 3, sizeof(linux_timeval), 0);
			if (status == 0) {
				uint32 wideSize = sizeof(linux_timeval);
				args[4] = put(&wideSize, sizeof(wideSize));
				status = args[4] != 0 ? 0 : -LX_EFAULT;
			}
			break;
		}
		case RENGUIN_I386_SECCOMP:		// (operation, flags, args)
		case RENGUIN_I386_PRCTL:		// (option, arg2, arg3, ...)
		{
			int index;
			if (call->kind == RENGUIN_I386_SECCOMP) {
				if (args[0] != 1)		// SECCOMP_SET_MODE_FILTER
					break;
				index = 2;
			} else {
				if (args[0] != 22 || args[1] != 2)
					break;				// PR_SET_SECCOMP, MODE_FILTER
				index = 2;
			}
			i386_sock_fprog in;
			if (!copy_in(&in, args[index], sizeof(in))) {
				status = -LX_EFAULT;
				break;
			}
			x86_sock_fprog out;
			memset(&out, 0, sizeof(out));
			out.len = in.len;
			out.filter = in.filter;
			args[index] = put(&out, sizeof(out));
			status = args[index] != 0 ? 0 : -LX_EFAULT;
			break;
		}

		case RENGUIN_I386_SHMCTL:		// (id, command, buffer)
			status = ipc_ctl_prepare(call, IPC_SHM, &args[1], &args[2]);
			break;
		case RENGUIN_I386_MSGCTL:
			status = ipc_ctl_prepare(call, IPC_MSG, &args[1], &args[2]);
			break;
		case RENGUIN_I386_SEMCTL:		// (id, number, command, union)
		{
			// the union holds a pointer for IPC_STAT/SET and GETALL/SETALL,
			// an int for SETVAL: 32 bits either way
			args[3] = (uint32)args[3];
			uint64 command = args[2] & ~(uint64)I386_IPC_64;
			if (command == I386_IPC_SET || ipc_is_stat(IPC_SEM, (int)command)
				|| command == I386_IPC_INFO) {
				status = ipc_ctl_prepare(call, IPC_SEM, &args[2], &args[3]);
			} else
				args[2] = command;
			break;
		}
		case RENGUIN_I386_MSGSND:		// (id, msgbuf*, size, flags)
		{
			// review of #131 (b): the converted message (an 8-byte type,
			// then the text) has at most half of the scratch area, 64 KiB;
			// a longer one is EINVAL, as above Linux's msgmax (security
			// model section 7)
			if (args[2] > kI386MessageMax) {
				status = -LX_EINVAL;
				break;
			}
			uint8* buffer = (uint8*)malloc(args[2] + 8);
			MemoryDeleter deleter(buffer);
			if (buffer == NULL) {
				status = -LX_ENOMEM;
				break;
			}
			int32 type;
			if (!copy_in(&type, args[1], 4)
				|| (args[2] > 0 && !copy_in(buffer + 8, args[1] + 4,
					args[2]))) {
				status = -LX_EFAULT;
				break;
			}
			int64 wideType = type;
			memcpy(buffer, &wideType, 8);
			args[1] = put(buffer, args[2] + 8);
			status = args[1] != 0 ? 0 : -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_MSGRCV:		// (id, msgbuf*, size, type, flags)
		{
			if (args[2] > kI386MessageMax)
				args[2] = kI386MessageMax;
			call->user[0] = args[1];
			call->aux[0] = args[2];
			args[3] = (uint64)(int64)(int32)args[3];
			args[1] = scratch(args[2] + 8);
			call->scratch[0] = args[1];
			status = args[1] != 0 ? 0 : -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_SHMAT_IPC:	// ipc's shmat: result through a
			call->user[0] = args[3];	// pointer (args[3], set by translate)
			args[3] = 0;
			break;

		case RENGUIN_I386_EXECVE:
			*_result = renguin_sys_execve(args[0], args[1], args[2], true);
			return false;
		case RENGUIN_I386_SIGRETURN:
			*_result = renguin_sys_sigreturn_i386(false);
			return false;
		case RENGUIN_I386_RT_SIGRETURN:
			*_result = renguin_sys_sigreturn_i386(true);
			return false;
		case RENGUIN_I386_CLONE3:		// (clone_args*, size)
			// clone_args is the same on i386; its tls is a struct
			// user_desc*, which renguin_create_thread() reads (PR 4)
			break;

		case RENGUIN_I386_SET_THREAD_AREA:	// (user_desc*)
			*_result = renguin_i386_set_thread_area(args[0]);
			return false;
		case RENGUIN_I386_GET_THREAD_AREA:	// (user_desc*)
			*_result = renguin_i386_get_thread_area(args[0]);
			return false;
		case RENGUIN_I386_MODIFY_LDT:	// (function, pointer, byte count)
			*_result = renguin_i386_modify_ldt(args[0], args[1], args[2]);
			return false;
	}
	if (status != 0) {
		*_result = status;
		return false;
	}
	return true;
}


/*!	Converts the x86-64 handler's results back into the program's i386
	structures. Returns the call's result.
*/
int64
renguin_i386_finish(renguin_i386_call* call, int64 result)
{
	int64 status = 0;
	switch (call->kind) {
		case RENGUIN_I386_STAT64:
		case RENGUIN_I386_FSTATAT64:
			if (result == 0)
				status = stat64_out(call, 0);
			break;
		case RENGUIN_I386_OLDSTAT:
			if (result == 0)
				status = stat_out(call, 0);
			break;
		case RENGUIN_I386_STATFS:
		case RENGUIN_I386_STATFS64:
			if (result == 0)
				status = statfs_out(call, 0,
					call->kind == RENGUIN_I386_STATFS64);
			break;
		case RENGUIN_I386_TIME:
			if (result >= 0 && call->user[0] != 0) {
				int32 value = (int32)result;
				if (!copy_out(call->user[0], &value, sizeof(value)))
					status = -LX_EFAULT;
			}
			if (result >= 0)
				result = (int32)result;
			break;
		case RENGUIN_I386_GETTIMEOFDAY:
			if (result == 0)
				status = timeval_out(call, 0);
			break;
		case RENGUIN_I386_TIMESPEC_OUT1:
			if (result == 0)
				status = timespec_out(call, 0);
			break;
		case RENGUIN_I386_NANOSLEEP:
		case RENGUIN_I386_CLOCK_NANOSLEEP:
			// the time left, after an interruption
			if (result == -LX_EINTR)
				timespec_out(call, 0);
			break;
		case RENGUIN_I386_TIMES:
		{
			int64 in[4];
			if (result != -LX_EFAULT && result_in(call, 0, in, sizeof(in))) {
				int32 out[4] = { (int32)in[0], (int32)in[1], (int32)in[2],
					(int32)in[3] };
				if (!copy_out(call->user[0], out, sizeof(out)))
					status = -LX_EFAULT;
			}
			if (result >= 0)
				result = (uint32)result;
			break;
		}
		case RENGUIN_I386_RUSAGE1:
			if (result == 0)
				status = rusage_out(call, 0);
			break;
		case RENGUIN_I386_WAIT4:
			if (result > 0)
				status = rusage_out(call, 0);
			break;
		case RENGUIN_I386_WAITID:
			if (result == 0) {
				status = siginfo_out(call, 0);
				if (status == 0)
					status = rusage_out(call, 1);
			}
			break;
		case RENGUIN_I386_SYSINFO:
		{
			x86_sysinfo in;
			if (result != 0 || !result_in(call, 0, &in, sizeof(in)))
				break;
			// as Linux's compat sysinfo: counts scaled into 32 bits by a
			// larger mem_unit when they do not fit
			uint32 unit = in.mem_unit != 0 ? in.mem_unit : 1;
			uint64 largest = 0;
			for (int i = 0; i < 6; i++)
				largest = max_c(largest, in.ram[i]);
			largest = max_c(largest, max_c(in.totalhigh, in.freehigh));
			int shift = 0;
			while ((largest >> shift) > 0xffffffffULL)
				shift++;
			i386_sysinfo out;
			memset(&out, 0, sizeof(out));
			out.uptime = (int32)in.uptime;
			for (int i = 0; i < 3; i++)
				out.loads[i] = (uint32)in.loads[i];
			for (int i = 0; i < 6; i++)
				out.ram[i] = (uint32)(in.ram[i] >> shift);
			out.procs = in.procs;
			out.totalhigh = (uint32)(in.totalhigh >> shift);
			out.freehigh = (uint32)(in.freehigh >> shift);
			out.mem_unit = unit << shift;
			if (!copy_out(call->user[0], &out, sizeof(out)))
				status = -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_GETRLIMIT:
		case RENGUIN_I386_OLD_GETRLIMIT:
		{
			linux_rlimit in;
			if (result != 0 || !result_in(call, 0, &in, sizeof(in)))
				break;
			uint32 top = call->kind == RENGUIN_I386_OLD_GETRLIMIT
				? 0x7fffffffu : I386_RLIM_INFINITY;
			uint32 out[2] = {
				in.rlim_cur > top ? top : (uint32)in.rlim_cur,
				in.rlim_max > top ? top : (uint32)in.rlim_max };
			if (!copy_out(call->user[0], out, sizeof(out)))
				status = -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_SETITIMER:
		case RENGUIN_I386_GETITIMER:
		{
			linux_timeval in[2];
			if (result != 0 || !result_in(call, 0, in, sizeof(in)))
				break;
			i386_timeval out[2] = {
				{ (int32)in[0].tv_sec, (int32)in[0].tv_usec },
				{ (int32)in[1].tv_sec, (int32)in[1].tv_usec } };
			if (!copy_out(call->user[0], out, sizeof(out)))
				status = -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_SELECT:
			// Linux writes the time left back
			if (result >= 0 || result == -LX_EINTR)
				timeval_out(call, 0);
			break;
		case RENGUIN_I386_PSELECT6:
		case RENGUIN_I386_PPOLL:
			if (result >= 0 || result == -LX_EINTR)
				timespec_out(call, 0);
			break;
		case RENGUIN_I386_RT_SIGACTION:
		case RENGUIN_I386_SIGACTION:
		{
			renguin_sigaction in;
			if (result != 0 || !result_in(call, 0, &in, sizeof(in)))
				break;
			if (call->kind == RENGUIN_I386_RT_SIGACTION) {
				i386_sigaction out = { (uint32)in.handler, (uint32)in.flags,
					(uint32)in.restorer,
					{ (uint32)in.mask, (uint32)(in.mask >> 32) } };
				if (!copy_out(call->user[0], &out, sizeof(out)))
					status = -LX_EFAULT;
			} else {
				i386_old_sigaction out = { (uint32)in.handler,
					(uint32)in.mask, (uint32)in.flags, (uint32)in.restorer };
				if (!copy_out(call->user[0], &out, sizeof(out)))
					status = -LX_EFAULT;
			}
			break;
		}
		case RENGUIN_I386_SIGPROCMASK:
		case RENGUIN_I386_SIGPENDING:
		{
			uint64 in;
			if (result != 0 || !result_in(call, 0, &in, sizeof(in)))
				break;
			uint32 out = (uint32)in;
			if (!copy_out(call->user[0], &out, sizeof(out)))
				status = -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_SIGALTSTACK:
		{
			linux_stack in;
			if (result != 0 || !result_in(call, 0, &in, sizeof(in)))
				break;
			i386_stack out = { (uint32)in.ss_sp, in.ss_flags,
				(uint32)in.ss_size };
			if (!copy_out(call->user[0], &out, sizeof(out)))
				status = -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_SIGTIMEDWAIT:
		case RENGUIN_I386_SIGTIMEDWAIT64:
			if (result > 0)
				status = siginfo_out(call, 0);
			break;
		case RENGUIN_I386_TIMER_SETTIME:
		case RENGUIN_I386_TIMER_GETTIME:
		{
			linux_timespec in[2];
			if (result != 0 || !result_in(call, 0, in, sizeof(in)))
				break;
			i386_timespec out[2];
			timespec_to_i386(in[0], &out[0]);
			timespec_to_i386(in[1], &out[1]);
			if (!copy_out(call->user[0], out, sizeof(out)))
				status = -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_SENDFILE:
		{
			int64 in;
			if (result < 0 || !result_in(call, 0, &in, sizeof(in)))
				break;
			int32 out = (int32)in;
			if (in > 0x7fffffff)
				status = -LX_EOVERFLOW;
			else if (!copy_out(call->user[0], &out, sizeof(out)))
				status = -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_GETDENTS:
		{
			if (result <= 0)
				break;
			uint8* in = (uint8*)malloc(result);
			uint32 capacity = (uint32)call->aux[0];
			uint8* out = (uint8*)malloc(capacity);
			MemoryDeleter inDeleter(in), outDeleter(out);
			if (in == NULL || out == NULL) {
				status = -LX_ENOMEM;
				break;
			}
			if (!copy_in(in, call->scratch[0], result)) {
				status = -LX_EFAULT;
				break;
			}
			fold_dirent64_inodes(fd_device((int)call->aux[1]), in, result);
			// linux_dirent: d_ino, d_off (32 bits), d_reclen, name, NUL,
			// d_type in the record's last byte (4-byte aligned)
			uint32 used = 0;
			for (int64 offset = 0; offset < result;) {
				// review of #131 (audit): a record's header must lie in
				// what was read before its length is used
				if (offset + (int64)offsetof(linux_dirent64, d_name) > result)
					break;
				const linux_dirent64* entry
					= (const linux_dirent64*)(in + offset);
				if (entry->d_reclen < offsetof(linux_dirent64, d_name)
					|| offset + entry->d_reclen > result)
					break;
				size_t nameLength = strnlen(entry->d_name,
					entry->d_reclen - offsetof(linux_dirent64, d_name));
				uint32 recordLength = (10 + nameLength + 2 + 3) & ~3u;
				if (used + recordLength > capacity)
					break;
				if ((uint32)entry->d_ino != entry->d_ino
					|| (int32)entry->d_off != entry->d_off) {
					status = -LX_EOVERFLOW;
					break;
				}
				uint8* record = out + used;
				memset(record, 0, recordLength);
				uint32 ino = (uint32)entry->d_ino;
				uint32 off = (uint32)entry->d_off;
				uint16 reclen = (uint16)recordLength;
				memcpy(record, &ino, 4);
				memcpy(record + 4, &off, 4);
				memcpy(record + 8, &reclen, 2);
				memcpy(record + 10, entry->d_name, nameLength);
				record[recordLength - 1] = entry->d_type;
				used += recordLength;
				offset += entry->d_reclen;
			}
			if (status != 0)
				break;
			if (!copy_out(call->user[0], out, used))
				status = -LX_EFAULT;
			else
				result = used;
			break;
		}
		case RENGUIN_I386_GETDENTS64:
		{
			if (result <= 0)
				break;
			uint8* buffer = (uint8*)malloc(result);
			MemoryDeleter bufferDeleter(buffer);
			if (buffer == NULL) {
				status = -LX_ENOMEM;
				break;
			}
			if (!copy_in(buffer, call->scratch[0], result)) {
				status = -LX_EFAULT;
				break;
			}
			fold_dirent64_inodes(fd_device((int)call->aux[1]), buffer,
				result);
			if (!copy_out(call->user[0], buffer, result))
				status = -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_STATX:
		{
			if (result != 0)
				break;
			uint8 buffer[kStatxSize];
			if (!result_in(call, 0, buffer, sizeof(buffer)))
				break;
			uint64 inode;
			memcpy(&inode, buffer + kStatxInodeOffset, sizeof(inode));
			// the device from stx_dev_major and stx_dev_minor, as glibc's
			// makedev() puts them together (fsops.cpp splits it so)
			uint32 major, minor;
			memcpy(&major, buffer + kStatxDevMajorOffset, sizeof(major));
			memcpy(&minor, buffer + kStatxDevMajorOffset + 4, sizeof(minor));
			uint64 device = ((uint64)(major & 0xfffff000) << 32)
				| ((major & 0xfff) << 8) | ((uint64)(minor & 0xffffff00) << 12)
				| (minor & 0xff);
			inode = i386_inode(device, inode);
			memcpy(buffer + kStatxInodeOffset, &inode, sizeof(inode));
			if (!copy_out(call->user[0], buffer, sizeof(buffer)))
				status = -LX_EFAULT;
			break;
		}
		case RENGUIN_I386_FCNTL:
		case RENGUIN_I386_FCNTL64:
		{
			if (call->aux[0] == 0 || result != 0)
				break;
			linux_flock in;
			if (!result_in(call, 0, &in, sizeof(in)))
				break;
			if (call->aux[0] == 1) {
				if (in.l_start != (int32)in.l_start
					|| in.l_len != (int32)in.l_len) {
					status = -LX_EOVERFLOW;
					break;
				}
				i386_flock out = { in.l_type, in.l_whence, (int32)in.l_start,
					(int32)in.l_len, in.l_pid };
				if (!copy_out(call->user[0], &out, sizeof(out)))
					status = -LX_EFAULT;
			} else {
				i386_flock64 out;
				out.l_type = in.l_type;
				out.l_whence = in.l_whence;
				out.l_start = in.l_start;
				out.l_len = in.l_len;
				out.l_pid = in.l_pid;
				if (!copy_out(call->user[0], &out, sizeof(out)))
					status = -LX_EFAULT;
			}
			break;
		}
		case RENGUIN_I386_RECVMSG:
			if (result >= 0) {
				i386_msghdr narrow;
				memcpy(&narrow, call->narrow[0], sizeof(narrow));
				status = msghdr_out(call->scratch[0], narrow, call->user[0]);
			}
			break;
		case RENGUIN_I386_SENDMMSG:
		case RENGUIN_I386_RECVMMSG:
		case RENGUIN_I386_RECVMMSG64:
		{
			if (result <= 0)
				break;
			// review of #131 (d): a copy-back that fails after the first
			// message gives the count so far, as Linux does (those
			// messages are consumed); only a failure at the first is
			// EFAULT
			for (int64 i = 0; i < result && i < (int64)call->aux[0]; i++) {
				uint64 wide = call->scratch[0] + i * sizeof(x86_mmsghdr);
				uint64 narrowAddress = call->user[0] + i * sizeof(i386_mmsghdr);
				x86_mmsghdr entry;
				bool done = copy_in(&entry, wide, sizeof(entry));
				if (done && call->kind != RENGUIN_I386_SENDMMSG) {
					i386_msghdr narrow;
					memcpy(&narrow, call->narrow[i], sizeof(narrow));
					done = msghdr_out(wide, narrow, narrowAddress) == 0;
				}
				if (done) {
					done = copy_out(
						narrowAddress + offsetof(i386_mmsghdr, len),
						&entry.len, sizeof(entry.len));
				}
				if (!done) {
					if (i == 0)
						return -LX_EFAULT;
					result = i;
					break;
				}
			}
			if (call->kind == RENGUIN_I386_RECVMMSG)
				timespec_out(call, 1);
			break;
		}
		case RENGUIN_I386_GETSOCKOPT:
			if (result == 0 && call->user[1] != 0) {
				status = timeval_out(call, 0);
				uint32 size = sizeof(i386_timeval);
				if (status == 0 && !copy_out(call->user[1], &size,
						sizeof(size)))
					status = -LX_EFAULT;
			}
			break;
		case RENGUIN_I386_SHMCTL:
		case RENGUIN_I386_MSGCTL:
		case RENGUIN_I386_SEMCTL:
			if (result >= 0 && call->user[0] != 0)
				status = ipc_ctl_finish(call);
			break;
		case RENGUIN_I386_MSGRCV:
		{
			if (result < 0)
				break;
			// review of #131 (audit): never more than the scratch space
			// prepare gave the handler
			if ((uint64)result > call->aux[0])
				result = call->aux[0];
			uint8* buffer = (uint8*)malloc(result + 8);
			MemoryDeleter deleter(buffer);
			if (buffer == NULL) {
				status = -LX_ENOMEM;
				break;
			}
			if (!copy_in(buffer, call->scratch[0], result + 8)) {
				status = -LX_EFAULT;
				break;
			}
			int64 type;
			memcpy(&type, buffer, 8);
			int32 narrowType = (int32)type;
			if (!copy_out(call->user[0], &narrowType, 4)
				|| (result > 0 && !copy_out(call->user[0] + 4, buffer + 8,
					result))) {
				status = -LX_EFAULT;
			}
			break;
		}
		case RENGUIN_I386_LLSEEK:
			if (result >= 0) {
				if (!copy_out(call->user[0], &result, sizeof(result)))
					status = -LX_EFAULT;
				else
					result = 0;
			}
			break;
		case RENGUIN_I386_SHMAT:
			// review of #131 (c): a segment attached where the program
			// cannot address it is detached again (Haiku chose the
			// address; there was no room below 4 GiB)
			if (result >= 0 && (uint64)result > 0xffffffffULL) {
				renguin_sys_shmdt((uint64)result);
				status = -LX_ENOMEM;
			}
			break;
		case RENGUIN_I386_SHMAT_IPC:
			if (result >= 0) {
				// as Linux's compat ipc(): the address through the third
				// argument, 0 as the result; review of #131 (c): detached
				// again if it lies above 4 GiB or cannot be passed back
				uint32 address = (uint32)result;
				if ((uint64)result > 0xffffffffULL) {
					renguin_sys_shmdt((uint64)result);
					status = -LX_ENOMEM;
				} else if (!copy_out(call->user[0], &address,
						sizeof(address))) {
					renguin_sys_shmdt((uint64)result);
					status = -LX_EFAULT;
				} else
					result = 0;
			}
			break;
	}
	return status != 0 ? status : result;
}
