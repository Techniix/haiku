/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * i386 layouts of the file calls (batch 18, roadmap R13b PR 3), without
 * libc. One line per check, then "ok"; a failing check prints
 * "<name>: FAIL <step>".
 *
 *  stat64     stat64, lstat64, fstat64 and fstatat64 fill the 96-byte
 *             i386 struct stat64 (size, mode, 64-bit st_ino equal to the
 *             low word in __st_ino); the old struct stat of newfstat
 *  statfs64   statfs64 and fstatfs64 with the 84-byte i386 struct, and
 *             a wrong size is EINVAL
 *  iovec      writev and readv with 8-byte i386 iovecs; preadv and
 *             pwritev with the offset split in two registers
 *  offsets    pread64, pwrite64, ftruncate64, truncate64 and
 *             fadvise64_64 with 64-bit offsets split in two registers
 *             (the high word used: a read at 4 GiB + 16 is past the end,
 *             a negative length EINVAL); _llseek's 64-bit result
 *  lseek      lseek's 32-bit offset is signed (-1 from SEEK_END)
 *  dirents    getdents (the i386 struct with 32-bit d_ino and d_off)
 *             and getdents64 list the same names
 *  flock64    fcntl64 F_SETLK64 and F_GETLK64 with the packed 24-byte
 *             i386 struct flock64; F_GETLK with the 16-byte struct flock
 *  utimes     utimensat (two i386 timespecs) and utimensat_time64 set
 *             the modification time stat64 reports
 *  poll       _newselect with an i386 timeval, poll
 */

#include "sys32.h"

#define O_RDONLY	0
#define O_RDWR		2
#define O_CREAT		0100
#define O_TRUNC		01000
#define O_DIRECTORY	0200000
#define O_LARGEFILE	0100000
#define AT_FDCWD	(-100)
#define AT_SYMLINK_NOFOLLOW	0x100

struct old_stat32 {
	u32		st_dev;
	u32		st_ino;
	u16		st_mode;
	u16		st_nlink;
	u16		st_uid;
	u16		st_gid;
	u32		st_rdev;
	u32		st_size;
	u32		st_blksize;
	u32		st_blocks;
	u32		st_atime_, st_atime_nsec, st_mtime_, st_mtime_nsec;
	u32		st_ctime_, st_ctime_nsec;
	u32		__unused4, __unused5;
};

struct statfs64_32 {
	u32		f_type;
	u32		f_bsize;
	u64		f_blocks;
	u64		f_bfree;
	u64		f_bavail;
	u64		f_files;
	u64		f_ffree;
	int		f_fsid[2];
	u32		f_namelen;
	u32		f_frsize;
	u32		f_flags;
	u32		f_spare[4];
} __attribute__((packed));

struct flock32 {
	short	l_type;
	short	l_whence;
	int		l_start;
	int		l_len;
	int		l_pid;
};

struct flock64_32 {
	short	l_type;
	short	l_whence;
	s64		l_start;
	s64		l_len;
	int		l_pid;
} __attribute__((packed));

static const char* kFile = "/tmp/renguin-i386-files";
static const char* kDir = "/tmp/renguin-i386-dir";
static char sBuffer[4096];

static int
stat64_check(void)
{
	long fd = call3(NR_open, kFile, O_RDWR | O_CREAT | O_TRUNC, 0640);
	if (fd < 0)
		return 1;
	if (call3(NR_write, fd, "0123456789", 10) != 10)
		return 2;
	struct stat64_32 st;
	memset(&st, 0xaa, sizeof(st));
	if (call2(NR_stat64, kFile, &st) != 0)
		return 3;
	if (st.st_size != 10 || (st.st_mode & 0170777) != 0100640
		|| st.st_nlink != 1 || (u32)st.st_ino != st.__st_ino)
		return 4;
	struct stat64_32 st2;
	memset(&st2, 0x55, sizeof(st2));
	if (call2(NR_fstat64, fd, &st2) != 0 || st2.st_ino != st.st_ino
		|| st2.st_size != 10)
		return 5;
	memset(&st2, 0x55, sizeof(st2));
	if (call2(NR_lstat64, kFile, &st2) != 0 || st2.st_ino != st.st_ino)
		return 6;
	memset(&st2, 0x55, sizeof(st2));
	if (call4(NR_fstatat64, AT_FDCWD, kFile, &st2, AT_SYMLINK_NOFOLLOW) != 0
		|| st2.st_ino != st.st_ino || st2.st_size != 10)
		return 7;
	struct old_stat32 old;
	memset(&old, 0x55, sizeof(old));
	if (call2(NR_newfstat, fd, &old) != 0 || old.st_size != 10
		|| old.st_ino != (u32)st.st_ino || (old.st_mode & 0170000) != 0100000)
		return 8;
	/* the 32-bit pointer is read as such: a buffer at the end of the
	   stack's words, not a 64-bit read */
	if (call2(NR_stat64, "/nonexistent-i386", &st2) != -2)
		return 9;
	call1(NR_close, fd);
	return 0;
}

static int
statfs64_check(void)
{
	struct statfs64_32 sf;
	memset(&sf, 0xaa, sizeof(sf));
	if (sizeof(sf) != 84)
		return 1;
	if (call3(NR_statfs64, "/", sizeof(sf), &sf) != 0)
		return 2;
	if (sf.f_bsize == 0 || sf.f_bsize == 0xaaaaaaaa || sf.f_namelen == 0
		|| sf.f_blocks == 0)
		return 3;
	long fd = call2(NR_open, "/", O_RDONLY | O_DIRECTORY);
	struct statfs64_32 sf2;
	memset(&sf2, 0x55, sizeof(sf2));
	if (fd < 0 || call3(NR_fstatfs64, fd, sizeof(sf2), &sf2) != 0
		|| sf2.f_type != sf.f_type || sf2.f_bsize != sf.f_bsize)
		return 4;
	if (call3(NR_fstatfs64, fd, 88, &sf2) != -22)
		return 5;
	call1(NR_close, fd);
	return 0;
}

static int
iovec_check(void)
{
	long fd = call3(NR_open, kFile, O_RDWR | O_CREAT | O_TRUNC, 0640);
	if (fd < 0)
		return 1;
	struct iovec32 out[3] = {
		{ (u32)"abc", 3 }, { (u32)"", 0 }, { (u32)"defgh", 5 } };
	if (call3(NR_writev, fd, out, 3) != 8)
		return 2;
	char a[4] = { 0 }, b[8] = { 0 };
	struct iovec32 in[2] = { { (u32)a, 2 }, { (u32)b, 6 } };
	if (call3(NR_llseek, fd, 0, 0) != -14) {
		/* _llseek with a NULL result pointer: EFAULT */
		return 3;
	}
	u32 low = 0, high = 0;
	u64 position = 7;
	if (call5(NR_llseek, fd, 0, 0, &position, 0) != 0 || position != 0)
		return 4;
	if (call3(NR_readv, fd, in, 2) != 8 || a[0] != 'a' || a[1] != 'b'
		|| b[0] != 'c' || b[5] != 'h')
		return 5;
	/* preadv: offset 3 = low word 3, high word 0 */
	memset(b, 0, sizeof(b));
	struct iovec32 one = { (u32)b, 2 };
	if (call5(NR_preadv, fd, &one, 1, 3, 0) != 2 || b[0] != 'd'
		|| b[1] != 'e')
		return 6;
	struct iovec32 rewrite = { (u32)"XY", 2 };
	if (call5(NR_pwritev, fd, &rewrite, 1, 6, 0) != 2)
		return 7;
	if (call5(NR_pread64, fd, b, 2, 6, 0) != 2 || b[0] != 'X')
		return 8;
	(void)low;
	(void)high;
	call1(NR_close, fd);
	return 0;
}

static int
offsets_check(void)
{
	/* the high word of each split offset is used: offsets at 4 GiB and
	   above are read, sought and refused without writing there (BFS has
	   no sparse files) */
	long fd = call3(NR_open, kFile, O_RDWR | O_CREAT | O_TRUNC | O_LARGEFILE,
		0640);
	if (fd < 0)
		return 1;
	if (call3(NR_write, fd, "0123456789ABCDEFGHIJ", 20) != 20)
		return 2;
	char buffer[8] = { 0 };
	/* 4 GiB + 16: low word 16, high word 1, past the end */
	if (call5(NR_pread64, fd, buffer, 4, 16, 1) != 0)
		return 3;
	if (call5(NR_pread64, fd, buffer, 4, 16, 0) != 4 || buffer[0] != 'G')
		return 4;
	if (call5(NR_pwrite64, fd, "Z", 1, 2, 0) != 1
		|| call5(NR_pread64, fd, buffer, 1, 2, 0) != 1 || buffer[0] != 'Z')
		return 5;
	s64 position = 0;
	if (call5(NR_llseek, fd, 1, 5, &position, 0) != 0
		|| position != 0x100000005LL)
		return 6;
	if (call3(NR_ftruncate64, fd, 8, 0) != 0)
		return 7;
	struct stat64_32 st;
	if (call2(NR_fstat64, fd, &st) != 0 || st.st_size != 8)
		return 8;
	/* a negative length (high word 0x80000000): EINVAL */
	if (call3(NR_ftruncate64, fd, 8, 0x80000000) != -22)
		return 9;
	if (call3(NR_truncate64, kFile, 100, 0) != 0
		|| call2(NR_fstat64, fd, &st) != 0 || st.st_size != 100)
		return 10;
	/* fd, offset low, high, length low, high, POSIX_FADV_SEQUENTIAL */
	if (call6(NR_fadvise64_64, fd, 0, 0, 100, 0, 2) != 0)
		return 11;
	call1(NR_close, fd);
	return 0;
}


static int
lseek_check(void)
{
	long fd = call3(NR_open, kFile, O_RDWR | O_CREAT | O_TRUNC, 0640);
	if (fd < 0)
		return 1;
	call3(NR_write, fd, "0123456789", 10);
	/* SEEK_END - 1 */
	if (call3(NR_lseek, fd, -1, 2) != 9)
		return 2;
	char c = 0;
	if (call3(NR_read, fd, &c, 1) != 1 || c != '9')
		return 3;
	call1(NR_close, fd);
	return 0;
}

struct old_dirent32 {
	u32		d_ino;
	u32		d_off;
	u16		d_reclen;
	char	d_name[1];
};

struct dirent64_32 {
	u64		d_ino;
	s64		d_off;
	u16		d_reclen;
	u8		d_type;
	char	d_name[1];
} __attribute__((packed));

static int
dirents_check(void)
{
	char path[64];
	call2(NR_mkdir, kDir, 0700);
	unsigned n = length(kDir);
	memcpy(path, kDir, n);
	memcpy(path + n, "/entry-one", 11);
	long file = call3(NR_open, path, O_RDWR | O_CREAT, 0600);
	if (file < 0)
		return 1;
	call1(NR_close, file);

	long fd = call2(NR_open, kDir, O_RDONLY | O_DIRECTORY);
	if (fd < 0)
		return 2;
	long size = call3(NR_getdents, fd, sBuffer, sizeof(sBuffer));
	if (size <= 0)
		return 3;
	int found = 0, dots = 0;
	for (long offset = 0; offset < size;) {
		struct old_dirent32* entry = (struct old_dirent32*)(sBuffer + offset);
		if (entry->d_reclen == 0 || entry->d_reclen > size - offset)
			return 4;
		if (same(entry->d_name, "entry-one") && entry->d_ino != 0)
			found++;
		if (same(entry->d_name, ".") || same(entry->d_name, ".."))
			dots++;
		/* d_type is the record's last byte: DT_REG, or DT_UNKNOWN where
		   the file system does not say (Renguin, as Linux allows) */
		u8 type = (u8)sBuffer[offset + entry->d_reclen - 1];
		if (same(entry->d_name, "entry-one") && type != 8 && type != 0)
			return 5;
		offset += entry->d_reclen;
	}
	if (found != 1 || dots != 2)
		return 6;
	call1(NR_close, fd);

	fd = call2(NR_open, kDir, O_RDONLY | O_DIRECTORY);
	size = call3(NR_getdents64, fd, sBuffer, sizeof(sBuffer));
	found = 0;
	for (long offset = 0; offset < size;) {
		struct dirent64_32* entry = (struct dirent64_32*)(sBuffer + offset);
		if (entry->d_reclen == 0)
			return 7;
		if (same(entry->d_name, "entry-one")
			&& (entry->d_type == 8 || entry->d_type == 0))
			found++;
		offset += entry->d_reclen;
	}
	if (found != 1)
		return 8;
	call1(NR_close, fd);
	call1(NR_unlink, path);
	call1(NR_rmdir, kDir);
	return 0;
}

static int
flock64_check(void)
{
	long fd = call3(NR_open, kFile, O_RDWR | O_CREAT | O_TRUNC, 0640);
	if (fd < 0)
		return 1;
	if (sizeof(struct flock64_32) != 24)
		return 2;
	/* F_WRLCK on [0x100000000, +16) */
	struct flock64_32 lock = { 1, 0, 0x100000000LL, 16, 0 };
	if (call3(NR_fcntl64, fd, 13, &lock) != 0)		/* F_SETLK64 */
		return 3;
	/* our own lock: F_GETLK64 reports F_UNLCK, the fields kept */
	struct flock64_32 probe = { 1, 0, 0x100000000LL, 1, 0 };
	if (call3(NR_fcntl64, fd, 12, &probe) != 0 || probe.l_type != 2
		|| probe.l_start != 0x100000000LL)
		return 4;
	struct flock32 small = { 0, 0, 0, 4, 0 };		/* F_RDLCK */
	if (call3(NR_fcntl, fd, 6, &small) != 0)		/* F_SETLK */
		return 5;
	struct flock32 probe32 = { 1, 0, 0, 4, 0 };
	if (call3(NR_fcntl, fd, 5, &probe32) != 0 || probe32.l_type != 2
		|| probe32.l_len != 4)
		return 6;
	/* F_GETFD and F_SETFD pass through */
	if (call3(NR_fcntl64, fd, 2, 1) != 0 || call2(NR_fcntl64, fd, 1) != 1)
		return 7;
	call1(NR_close, fd);
	return 0;
}

static int
utimes_check(void)
{
	struct timespec32 times[2] = { { 1000000, 0 }, { 2000000, 500 } };
	if (call4(NR_utimensat, AT_FDCWD, kFile, times, 0) != 0)
		return 1;
	struct stat64_32 st;
	/* the modification time (BFS keeps no access time) */
	if (call2(NR_stat64, kFile, &st) != 0 || st.st_mtime_ != 2000000)
		return 2;
	struct timespec64 times64[2] = { { 3000000, 0 }, { 0x7fff0000LL, 0 } };
	if (call4(NR_utimensat64, AT_FDCWD, kFile, times64, 0) != 0)
		return 3;
	if (call2(NR_stat64, kFile, &st) != 0 || st.st_mtime_ != 0x7fff0000)
		return 4;
	/* UTIME_OMIT for both: nothing changes */
	struct timespec32 omit[2] = { { 0, 0x3ffffffe }, { 0, 0x3ffffffe } };
	if (call4(NR_utimensat, AT_FDCWD, kFile, omit, 0) != 0
		|| call2(NR_stat64, kFile, &st) != 0 || st.st_mtime_ != 0x7fff0000)
		return 5;
	return 0;
}

static int
poll_check(void)
{
	int fds[2];
	if (call1(NR_pipe, fds) != 0)
		return 1;
	u32 readSet[32] = { 0 };
	readSet[0] = 1u << fds[0];
	struct timeval32 timeout = { 0, 20000 };
	if (call5(NR_select, fds[0] + 1, readSet, 0, 0, &timeout) != 0)
		return 2;
	call3(NR_write, fds[1], "x", 1);
	readSet[0] = 1u << fds[0];
	timeout.tv_sec = 1;
	timeout.tv_usec = 0;
	if (call5(NR_select, fds[0] + 1, readSet, 0, 0, &timeout) != 1
		|| readSet[0] != (1u << fds[0]))
		return 3;
	struct { int fd; short events, revents; } pfd = { fds[0], 1, 0 };
	if (call3(NR_poll, &pfd, 1, 0) != 1 || pfd.revents != 1)
		return 4;
	call1(NR_close, fds[0]);
	call1(NR_close, fds[1]);
	return 0;
}

void
start(unsigned long* stack)
{
	(void)stack;
	check("stat64", stat64_check());
	check("statfs64", statfs64_check());
	check("iovec", iovec_check());
	check("offsets", offsets_check());
	check("lseek", lseek_check());
	check("dirents", dirents_check());
	check("flock64", flock64_check());
	check("utimes", utimes_check());
	check("poll", poll_check());
	call1(NR_unlink, kFile);
	say("ok");
	quit(0);
}
