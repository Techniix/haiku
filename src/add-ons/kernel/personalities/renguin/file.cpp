/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * Linux file and descriptor system calls.
 *
 * These wrap Haiku's VFS, translating Linux open/fcntl flags, struct stat,
 * struct flock, linux_dirent64 and *at() conventions; the FreeBSD
 * counterparts are in sys/compat/linux/linux_file.c and linux_stats.c.
 * Linux and Haiku both use AT_FDCWD == -100, so directory FDs pass through.
 *
 * Haiku's _user_* calls accept the Linux program's own buffers directly.
 * Where they need a pointer the program did not supply (a translated path, a
 * size_t*, a converted struct), it is placed in user scratch space; see
 * usermem.cpp. Kernel-side calls that take kernel buffers (vfs_read_stat()
 * with kernel = false) are used where Haiku exports them.
 *
 * Absolute paths are first looked up in the Linux root; see path.cpp.
 */


#include "renguin.h"
#include "linux_defs.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <KernelExport.h>
#include <NodeMonitor.h>
#include <fs_info.h>

#include <AutoDeleter.h>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <kernel.h>
#include <syscalls.h>
#include <team.h>
#include <thread.h>
#include <vfs.h>
#include <fs/fd.h>


int
open_flags_to_haiku(uint64 flags)
{
	int result = (int)(flags & LX_O_ACCMODE);	// RDONLY/WRONLY/RDWR match
	if ((flags & LX_O_PATH) == LX_O_PATH)
		result = O_RDONLY;		// Haiku has no O_PATH; a read-only open is
								// the closest thing for directories and
								// readable files
	if ((flags & LX_O_CREAT) != 0)
		result |= O_CREAT;
	if ((flags & LX_O_EXCL) != 0)
		result |= O_EXCL;
	if ((flags & LX_O_TRUNC) != 0)
		result |= O_TRUNC;
	if ((flags & LX_O_APPEND) != 0)
		result |= O_APPEND;
	if ((flags & LX_O_NONBLOCK) != 0)
		result |= O_NONBLOCK;
	if ((flags & LX_O_CLOEXEC) != 0)
		result |= O_CLOEXEC;
	if ((flags & LX_O_DIRECTORY) != 0)
		result |= O_DIRECTORY;
	if ((flags & LX_O_NOFOLLOW) != 0)
		result |= O_NOFOLLOW;
	if ((flags & LX_O_NOCTTY) != 0)
		result |= O_NOCTTY;
	if ((flags & LX_O_SYNC) == LX_O_SYNC)
		result |= O_SYNC;
	else if ((flags & LX_O_DSYNC) != 0)
		result |= O_DSYNC;
	if ((flags & LX_O_DIRECT) != 0)
		result |= O_DIRECT;
	// O_LARGEFILE and O_NOATIME have no meaning on Haiku.
	return result;
}


static uint64
open_flags_from_haiku(int flags)
{
	uint64 result = flags & O_ACCMODE;
	if ((flags & O_APPEND) != 0)
		result |= LX_O_APPEND;
	if ((flags & O_NONBLOCK) != 0)
		result |= LX_O_NONBLOCK;
	if ((flags & O_SYNC) != 0)
		result |= LX_O_SYNC;
	else if ((flags & O_DSYNC) != 0)
		result |= LX_O_DSYNC;
	if ((flags & O_DIRECT) != 0)
		result |= LX_O_DIRECT;
	return result | LX_O_LARGEFILE;
}


/*!	The access time Linux programs are shown for \a source.

	BFS stores no access time: it reports the current time as st_atime
	(bfs/kernel_interface.cpp), so a file always looks as if it had just
	been read, and an access time set with utimensat() is not kept. Linux
	programs that look at access times misbehave with "now": find -atime and
	-amin match nothing old, tmpreaper and systemd-tmpfiles never see a file
	as unused, shells and mail readers decide whether an mbox has new mail
	from mtime > atime, backup and sync tools see every file as changed.
	Renguin shows such files the way Linux shows them on a volume mounted
	with noatime: the access time equals the modification time. packagefs
	already does this for Haiku programs. Volumes that keep an access time
	(ramfs, the ext2/3/4, FAT and NTFS drivers...) report theirs unchanged.

	Keeping explicitly set access times in an attribute was the other
	option; it was not taken because every stat() would then have to open
	and read an attribute (ls -l of a large directory would cost several
	times as much), and native programs would still see another time.
	(Decision recorded in the roadmap's F-27 entry, 2026-11-14.)
*/
static bool
volume_stores_access_time(dev_t device)
{
	static struct {
		dev_t	device;
		bool	stores;
	} sCache[8];
	static int32 sNext = 0;

	for (int i = 0; i < 8; i++) {
		if (sCache[i].device == device && device != 0)
			return sCache[i].stores;
	}
	fs_info info;
	bool stores = true;
	if (_kern_read_fs_info(device, &info) == B_OK)
		stores = strcmp(info.fsh_name, "bfs") != 0;
	int slot = atomic_add(&sNext, 1) & 7;
	sCache[slot].device = device;
	sCache[slot].stores = stores;
	return stores;
}


void
renguin_linux_atime(const struct stat& source, struct timespec* _atime)
{
	*_atime = volume_stores_access_time(source.st_dev)
		? source.st_atim : source.st_mtim;
}


//! Translate a Haiku struct stat into the Linux x86-64 layout.
static void
stat_to_linux(const struct stat& source, linux_stat& dest)
{
	memset(&dest, 0, sizeof(dest));
	dest.st_dev = (uint32)source.st_dev;
	dest.st_ino = source.st_ino;
	dest.st_nlink = source.st_nlink;
	// The S_IF* type bits and permission bits match Linux. Drop Haiku's
	// attribute/index type bits, which Linux has no room for.
	dest.st_mode = source.st_mode & 0177777;
	dest.st_uid = renguin_linux_id(source.st_uid);
	dest.st_gid = renguin_linux_gid(source.st_gid);
	dest.st_rdev = (uint32)source.st_rdev;
	dest.st_size = source.st_size;
	dest.st_blksize = source.st_blksize;
	dest.st_blocks = source.st_blocks;
	struct timespec atime;
	renguin_linux_atime(source, &atime);
	dest.st_atime_sec = atime.tv_sec;
	dest.st_atime_nsec = atime.tv_nsec;
	dest.st_mtime_sec = source.st_mtim.tv_sec;
	dest.st_mtime_nsec = source.st_mtim.tv_nsec;
	dest.st_ctime_sec = source.st_ctim.tv_sec;
	dest.st_ctime_nsec = source.st_ctim.tv_nsec;
}


static int64
copy_stat_out(const struct stat& st, uint64 statbuf)
{
	linux_stat out;
	stat_to_linux(st, out);
	if (renguin_copy_out(statbuf, &out, sizeof(out)) != B_OK)
		return -LX_EFAULT;
	return 0;
}


//! A kernel path buffer that frees itself.
struct PathBuffer {
	PathBuffer() : path((char*)malloc(B_PATH_NAME_LENGTH)) {}
	~PathBuffer() { free(path); }
	char* path;
};


/*!	For a path whose translation led into /proc (RENGUIN_STATUS_IN_PROC):
	the Linux /proc path, copied from the scratch copy at \a userCopy and
	normalized. 0, or a negative Linux errno.
*/
static int64
proc_path_from_scratch(uint64 userCopy, char* procPath, size_t procPathSize)
{
	PathBuffer linuxPath;
	if (linuxPath.path == NULL)
		return -LX_ENOMEM;
	if (user_strlcpy(linuxPath.path, (const char*)(addr_t)userCopy,
			B_PATH_NAME_LENGTH) < 0) {
		return -LX_EFAULT;
	}
	return renguin_proc_path(LX_AT_FDCWD, linuxPath.path, procPath,
		procPathSize) ? 0 : -LX_ENOENT;
}


/*!	R3a: the walk of a user path inside a namespace, given up at the end of
	the scope.
*/
struct NamespacePath : renguin_ns_path {
	status_t status;

	NamespacePath(int dirfd, uint64 path, uint32 flags)
	{
		status = renguin_ns_user_lookup(dirfd, path, flags, this);
	}

	~NamespacePath()
	{
		renguin_ns_path_put(this);
	}
};


//! Whether a write by name to \a st on a read-only mount is EROFS: files,
//! directories and links (devices, FIFOs and sockets stay writable).
static bool
rofs_applies(const struct stat& st)
{
	return S_ISREG(st.st_mode) || S_ISDIR(st.st_mode) || S_ISLNK(st.st_mode);
}


uint32
renguin_current_umask()
{
	renguin_team* data = renguin_current_team();
	return data != NULL ? data->umask : 022;
}


// #pragma mark - I/O


/*!	Batch 20 (LTP read02, readv02): Linux's answer for a read or write that
	Haiku refused. A descriptor without a read or write hook is
	B_BAD_VALUE in Haiku; for a directory Linux says EISDIR. A buffer the
	program cannot access (PROT_NONE) fails Haiku's copy with
	B_PERMISSION_DENIED; Linux says EFAULT. The buffer is probed only then,
	so a file system's own EACCES stays EACCES when the buffer is fine.
*/
static int64
io_result(int fd, ssize_t result, uint64 buffer)
{
	if (result >= 0)
		return result;
	if (result == B_BAD_VALUE) {
		struct stat st;
		if (vfs_read_stat(fd, NULL, false, &st, false) == B_OK
			&& S_ISDIR(st.st_mode)) {
			return -LX_EISDIR;
		}
	}
	if (result == B_PERMISSION_DENIED) {
		uint8 probe;
		if (user_memcpy(&probe, (const void*)(addr_t)buffer, 1) != B_OK)
			return -LX_EFAULT;
	}
	return renguin_encode(result);
}


int64
renguin_sys_read(int fd, uint64 buffer, uint64 count)
{
	if (renguin_is_signalfd(fd))
		return renguin_signalfd_read(fd, buffer, count);
	return io_result(fd, _user_read(fd, -1, (void*)(addr_t)buffer,
		(size_t)count), buffer);
}


int64
renguin_sys_write(int fd, uint64 buffer, uint64 count)
{
	// (R2: /proc/<pid>/uid_map, gid_map and setgroups are written through
	// their descriptor's own write hook, procfs.cpp's content_write())
	bool handled;
	int64 result = renguin_netlink_write(fd, buffer, count, false, &handled);
	if (handled)
		return result;
	return io_result(fd, _user_write(fd, -1, (const void*)(addr_t)buffer,
		(size_t)count), buffer);
}


int64
renguin_sys_pread64(int fd, uint64 buffer, uint64 count, int64 offset)
{
	if (offset < 0)
		return -LX_EINVAL;
	return io_result(fd, _user_read(fd, offset, (void*)(addr_t)buffer,
		(size_t)count), buffer);
}


int64
renguin_sys_pwrite64(int fd, uint64 buffer, uint64 count, int64 offset)
{
	if (offset < 0)
		return -LX_EINVAL;
	return io_result(fd, _user_write(fd, offset,
		(const void*)(addr_t)buffer, (size_t)count), buffer);
}


//! Linux readv/writev: loop over the iovec in user memory, one _user_* call
//! each. Partial progress is returned, matching Linux.
static int64
do_vector_io(int fd, uint64 iov, uint64 count, bool write, off_t position = -1)
{
	if ((int64)count < 0 || count > 1024)	// UIO_MAXIOV
		return -LX_EINVAL;

	// batch 20 (LTP readv02, writev01): the whole vector is checked before
	// any I/O, as Linux's import_iovec() does: an unreadable vector is
	// EFAULT, a length that is negative as an ssize_t, or a sum of lengths
	// that overflows one, EINVAL
	uint64 sum = 0;
	for (uint64 i = 0; i < count; i++) {
		linux_iovec vec;
		if (renguin_copy_in(&vec, iov + i * sizeof(linux_iovec), sizeof(vec))
				!= B_OK) {
			return -LX_EFAULT;
		}
		if ((int64)vec.iov_len < 0 || vec.iov_len > (uint64)INT64_MAX - sum)
			return -LX_EINVAL;
		sum += vec.iov_len;
	}

	// (R2: a map or setgroups file takes one write(); as in Linux's loop
	// over the vector, the second piece fails with EINVAL because the
	// position is no longer 0, and the first piece's count is returned)
	int64 total = 0;
	for (uint64 i = 0; i < count; i++) {
		linux_iovec vec;
		if (renguin_copy_in(&vec, iov + i * sizeof(linux_iovec), sizeof(vec))
				!= B_OK) {
			return total > 0 ? total : -LX_EFAULT;
		}
		if (vec.iov_len == 0)
			continue;
		// fix/scratch-window-hardening: no buffer in the kernel-only window
		if (renguin_in_scratch_window(vec.iov_base, vec.iov_len))
			return total > 0 ? total : -LX_EFAULT;

		ssize_t done = write
			? _user_write(fd, position, (const void*)(addr_t)vec.iov_base,
				vec.iov_len)
			: _user_read(fd, position, (void*)(addr_t)vec.iov_base,
				vec.iov_len);
		if (done < 0) {
			if (total > 0) {
				renguin_cancel_restart();
				return total;
			}
			return io_result(fd, done, vec.iov_base);
		}
		total += done;
		if (position >= 0)
			position += done;
		if ((uint64)done < vec.iov_len)
			break;		// short read/write ends the sequence
	}
	return total;
}


/*!	preadv(), pwritev() and their "2" variants (glibc's and musl's
	pwritev() use pwritev2 when available). An offset of -1 in the "2"
	variants means the current file position. RWF_* flags (hints such as
	RWF_HIPRI, RWF_DSYNC) are accepted; RWF_NOWAIT and RWF_APPEND are not
	supported (EOPNOTSUPP), as on file systems without them.
*/
int64
renguin_sys_preadv(int fd, uint64 iov, uint64 count, int64 position,
	uint64 flags, bool write, bool variant2)
{
	const uint64 kNoWait = 0x8, kAppend = 0x10;
	if ((flags & (kNoWait | kAppend)) != 0)
		return -LX_EOPNOTSUPP;
	if (position < 0 && !(variant2 && position == -1))
		return -LX_EINVAL;
	if (position >= 0) {
		// Positioned I/O on a pipe or socket is ESPIPE on Linux.
		struct stat st;
		if (vfs_read_stat(fd, NULL, false, &st, false) == B_OK
			&& (S_ISFIFO(st.st_mode) || S_ISSOCK(st.st_mode))) {
			return -LX_ESPIPE;
		}
	}
	return do_vector_io(fd, iov, count, write, position);
}


int64
renguin_sys_writev(int fd, uint64 iov, uint64 count)
{
	bool handled;
	int64 result = renguin_netlink_write(fd, iov, count, true, &handled);
	if (handled)
		return result;
	return do_vector_io(fd, iov, count, true);
}


int64
renguin_sys_readv(int fd, uint64 iov, uint64 count)
{
	return do_vector_io(fd, iov, count, false);
}


// #pragma mark - Opening and closing


int64
renguin_sys_openat(int dirfd, uint64 path, uint64 flags, uint64 mode)
{
	if ((flags & LX_O_TMPFILE) == LX_O_TMPFILE)
		return -LX_EOPNOTSUPP;

	// R3a: inside a mount namespace, the walk by vnode (mountns.cpp)
	if (renguin_ns_active())
		return renguin_ns_open(dirfd, path, flags, mode, 0);

	char procPath[RENGUIN_PROC_PATH_MAX];
	int64 isProc = renguin_user_proc_path(dirfd, path, procPath,
		sizeof(procPath));
	if (isProc < 0)
		return isProc;
	if (isProc > 0)
		return renguin_proc_open(procPath, flags);

	uint32 pathFlags = 0;
	if ((flags & LX_O_CREAT) != 0)
		pathFlags |= RENGUIN_PATH_MAY_CREATE;
	if ((flags & LX_O_NOFOLLOW) == 0)
		pathFlags |= RENGUIN_PATH_FOLLOW_LEAF;

	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	status_t status;
	uint64 hostPath = renguin_user_path(&scratch, path, pathFlags, &status,
		dirfd);
	if (status == RENGUIN_STATUS_IN_PROC) {
		int64 result = proc_path_from_scratch(hostPath, procPath,
			sizeof(procPath));
		return result != 0 ? result : renguin_proc_open(procPath, flags);
	}
	if (status != B_OK)
		return renguin_encode(status);
	if ((flags & LX_O_CREAT) != 0 && renguin_creates_shadow(dirfd, hostPath))
		return -LX_EISDIR;		// Haiku's /boot, a directory (path.cpp)

	int fd = _user_open(dirfd, (const char*)(addr_t)hostPath,
		open_flags_to_haiku(flags),
		(int)(mode & 07777 & ~renguin_current_umask()));
	if (fd < 0 && (flags & (LX_O_CREAT | LX_O_ACCMODE)) == 0) {
		// Some file systems may refuse open() on a directory outright. A
		// read-only open of a directory is always an open_dir() for us.
		int dirFD = _user_open_dir(dirfd, (const char*)(addr_t)hostPath);
		if (dirFD >= 0) {
			if ((flags & LX_O_CLOEXEC) != 0)
				_user_fcntl(dirFD, F_SETFD, FD_CLOEXEC);
			return dirFD;
		}
	}
	if (fd < 0)
		return renguin_encode(fd);

	// On Linux, any FD opened on a directory can be read with getdents64:
	// that is how glibc's and musl's opendir() work. A Haiku FD opened with
	// open() on a directory is a file FD without a read_dir hook. Turn it into
	// a directory FD with the same number, exactly as Haiku's own fdopendir()
	// does (src/system/libroot/posix/dirent.cpp).
	struct stat st;
	if ((flags & LX_O_CREAT) == 0
		&& vfs_read_stat(fd, NULL, false, &st, false) == B_OK
		&& S_ISDIR(st.st_mode)) {
		int dirFD = _user_open_dir(fd, NULL);
		if (dirFD < 0) {
			_user_close(fd);
			return renguin_encode(dirFD);
		}
		int result = _user_dup2(dirFD, fd,
			(flags & LX_O_CLOEXEC) != 0 ? O_CLOEXEC : 0);
		_user_close(dirFD);
		if (result < 0) {
			_user_close(fd);
			return renguin_encode(result);
		}
	}
	return fd;
}


int64
renguin_sys_close(int fd)
{
	return renguin_encode(_user_close(fd));
}


int64
renguin_sys_lseek(int fd, int64 offset, int whence)
{
	// Linux SEEK_SET/CUR/END/DATA/HOLE (0-4) match Haiku's.
	if (whence < 0 || whence > 4)
		return -LX_EINVAL;
	int64 procResult;
	if (renguin_proc_lseek(fd, offset, whence, &procResult))
		return procResult;
	off_t position = _user_seek(fd, offset, whence);
	if (position == ESPIPE) {
		// R19: Haiku's directory descriptors have no seek operation.
		// lseek(fd, 0, SEEK_SET) rewinds a directory, as glibc's and musl's
		// rewinddir() expect; other positions are EINVAL (getdents64's
		// d_off counts within one call, so seekdir() has nothing to go to).
		struct stat st;
		if (vfs_read_stat(fd, NULL, false, &st, false) == B_OK
			&& S_ISDIR(st.st_mode)) {
			if (whence != SEEK_SET || offset != 0)
				return -LX_EINVAL;
			return renguin_encode(_user_rewind_dir(fd));
		}
	}
	return renguin_encode(position);
}


// #pragma mark - stat


int64
renguin_sys_fstat(int fd, uint64 statbuf)
{
	struct stat st;
	if (renguin_proc_fstat(fd, &st))
		return copy_stat_out(st, statbuf);
	status_t status = vfs_read_stat(fd, NULL, false, &st, false);
	if (status != B_OK)
		return renguin_encode(status);
	return copy_stat_out(st, statbuf);
}


/*!	stat() of a path relative to \a dirfd, with the *at() flags
	AT_SYMLINK_NOFOLLOW and AT_EMPTY_PATH (and AT_NO_AUTOMOUNT, ignored).
	Shared by newfstatat and statx. Returns 0 or a negative Linux errno.
*/
int64
renguin_stat_at(int dirfd, uint64 path, uint64 flags, struct stat* st,
	int32* _mountID)
{
	bool traverse = (flags & LX_AT_SYMLINK_NOFOLLOW) == 0;
	if (_mountID != NULL)
		*_mountID = -1;

	if (renguin_ns_active()) {
		// R3a: the walk by vnode; an empty path is the descriptor's own
		char first;
		if (renguin_copy_in(&first, path, 1) != B_OK)
			return -LX_EFAULT;
		if (first != '\0') {
			NamespacePath found(dirfd, path,
				traverse ? RENGUIN_NS_FOLLOW : 0);
			if (found.status != B_OK)
				return renguin_encode(found.status);
			if (found.in_proc)
				return renguin_proc_stat(found.proc_path, traverse, st);
			if (_mountID != NULL)
				*_mountID = found.mount_id;
			status_t status = vfs_stat_vnode(found.vnode, st);
			return status != B_OK ? renguin_encode(status) : 0;
		}
	}

	char procPath[RENGUIN_PROC_PATH_MAX];
	int64 isProc = renguin_user_proc_path(dirfd, path, procPath,
		sizeof(procPath));
	if (isProc < 0)
		return isProc;
	if (isProc > 0)
		return renguin_proc_stat(procPath, traverse, st);

	PathBuffer buffer;
	if (buffer.path == NULL)
		return -LX_ENOMEM;

	status_t status = renguin_get_user_path(path,
		traverse ? RENGUIN_PATH_FOLLOW_LEAF : 0, buffer.path,
		B_PATH_NAME_LENGTH, dirfd);
	if (status == RENGUIN_STATUS_IN_PROC) {
		if (!renguin_proc_path(LX_AT_FDCWD, buffer.path, procPath,
				sizeof(procPath))) {
			return -LX_ENOENT;
		}
		return renguin_proc_stat(procPath, traverse, st);
	}
	if (status != B_OK)
		return renguin_encode(status);

	if (buffer.path[0] == '\0') {
		// fstat(dirfd), or stat(".") for AT_FDCWD.
		if ((flags & LX_AT_EMPTY_PATH) == 0)
			return -LX_ENOENT;
		if (renguin_proc_fstat(dirfd, st))
			return 0;
		if (dirfd == LX_AT_FDCWD)
			status = vfs_read_stat(dirfd, ".", traverse, st, false);
		else
			status = vfs_read_stat(dirfd, NULL, traverse, st, false);
	} else {
		status = vfs_read_stat(dirfd, buffer.path, traverse, st, false);
	}
	return status != B_OK ? renguin_encode(status) : 0;
}


int64
renguin_sys_newfstatat(int dirfd, uint64 path, uint64 statbuf, uint64 flags)
{
	if ((flags & ~(uint64)(LX_AT_SYMLINK_NOFOLLOW | LX_AT_EMPTY_PATH
			| LX_AT_NO_AUTOMOUNT)) != 0) {
		return -LX_EINVAL;
	}

	struct stat st;
	int64 result = renguin_stat_at(dirfd, path, flags, &st);
	if (result != 0)
		return result;
	return copy_stat_out(st, statbuf);
}


// #pragma mark - Links and access


int64
renguin_sys_readlinkat(int dirfd, uint64 path, uint64 buffer, uint64 size)
{
	if ((int64)size <= 0)
		return -LX_EINVAL;

	PathBuffer kernelPath;
	if (kernelPath.path == NULL)
		return -LX_ENOMEM;

	if (renguin_ns_active()) {
		// R3a: the link itself, found by the walk
		NamespacePath found(dirfd, path, 0);
		if (found.status != B_OK)
			return renguin_encode(found.status);
		int64 length;
		if (found.in_proc) {
			length = renguin_proc_readlink(found.proc_path, kernelPath.path,
				B_PATH_NAME_LENGTH);
		} else {
			size_t linkLength = B_PATH_NAME_LENGTH - 1;
			status_t status = vfs_read_symlink_vnode(found.vnode,
				kernelPath.path, &linkLength);
			length = status == B_OK ? (int64)linkLength
				: status == B_BAD_VALUE ? -LX_EINVAL : renguin_encode(status);
		}
		if (length < 0)
			return length;
		size_t toCopy = (uint64)length < size ? (size_t)length : (size_t)size;
		if (renguin_copy_out(buffer, kernelPath.path, toCopy) != B_OK)
			return -LX_EFAULT;
		return toCopy;
	}
	ssize_t length = renguin_copy_string_in(kernelPath.path, path,
		B_PATH_NAME_LENGTH);
	if (length < 0)
		return renguin_encode(length);

	char procPath[RENGUIN_PROC_PATH_MAX];
	if (renguin_proc_path(dirfd, kernelPath.path, procPath, sizeof(procPath))) {
		int64 length = renguin_proc_readlink(procPath, kernelPath.path,
			B_PATH_NAME_LENGTH);
		if (length < 0)
			return length;
		size_t toCopy = (uint64)length < size ? (size_t)length : (size_t)size;
		if (renguin_copy_out(buffer, kernelPath.path, toCopy) != B_OK)
			return -LX_EFAULT;
		return toCopy;
	}

	status_t status = renguin_get_user_path(path, 0, kernelPath.path,
		B_PATH_NAME_LENGTH, dirfd);
	if (status == RENGUIN_STATUS_IN_PROC) {
		if (!renguin_proc_path(LX_AT_FDCWD, kernelPath.path, procPath,
				sizeof(procPath))) {
			return -LX_ENOENT;
		}
		int64 length = renguin_proc_readlink(procPath, kernelPath.path,
			B_PATH_NAME_LENGTH);
		if (length < 0)
			return length;
		size_t toCopy = (uint64)length < size ? (size_t)length : (size_t)size;
		if (renguin_copy_out(buffer, kernelPath.path, toCopy) != B_OK)
			return -LX_EFAULT;
		return toCopy;
	}
	if (status != B_OK)
		return renguin_encode(status);

	// _user_read_link() wants the path, the buffer and the size in user
	// memory. Read into scratch space, then copy what fits: Linux truncates
	// silently and does not NUL-terminate.
	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	size_t linkBufferSize = B_PATH_NAME_LENGTH;
	uint64 userPath = renguin_scratch_put(&scratch, kernelPath.path,
		strlen(kernelPath.path) + 1);
	uint64 userSize = renguin_scratch_put(&scratch, &linkBufferSize,
		sizeof(linkBufferSize));
	uint64 userLink = renguin_scratch_alloc(&scratch, linkBufferSize);
	if (userPath == 0 || userSize == 0 || userLink == 0)
		return -LX_EFAULT;

	status = _user_read_link(dirfd, (const char*)(addr_t)userPath,
		(char*)(addr_t)userLink, (size_t*)(addr_t)userSize);
	if (status != B_OK)
		return status == B_BAD_VALUE ? -LX_EINVAL : renguin_encode(status);

	size_t linkLength;
	if (user_memcpy(&linkLength, (void*)(addr_t)userSize, sizeof(linkLength))
			!= B_OK) {
		return -LX_EFAULT;
	}
	if (linkLength > B_PATH_NAME_LENGTH)
		linkLength = B_PATH_NAME_LENGTH;
	size_t toCopy = linkLength < size ? linkLength : (size_t)size;
	if (user_memcpy(kernelPath.path, (void*)(addr_t)userLink, toCopy) != B_OK
		|| renguin_copy_out(buffer, kernelPath.path, toCopy) != B_OK) {
		return -LX_EFAULT;
	}
	return toCopy;
}


int64
renguin_sys_faccessat(int dirfd, uint64 path, uint64 mode, uint64 flags)
{
	// R_OK/W_OK/X_OK/F_OK have the same values on both systems.
	if ((mode & ~(uint64)7) != 0
		|| (flags & ~(uint64)(LX_AT_EACCESS | LX_AT_SYMLINK_NOFOLLOW
			| LX_AT_EMPTY_PATH)) != 0) {
		return -LX_EINVAL;
	}

	if (renguin_ns_active()) {
		// R3a: the walk by vnode; W_OK on a read-only mount is EROFS
		NamespacePath found(dirfd, path,
			((flags & LX_AT_SYMLINK_NOFOLLOW) == 0 ? RENGUIN_NS_FOLLOW : 0)
			| ((flags & LX_AT_EMPTY_PATH) != 0 ? RENGUIN_NS_EMPTY : 0));
		if (found.status != B_OK)
			return renguin_encode(found.status);
		if (found.in_proc) {
			return renguin_proc_access(found.proc_path, (int)mode,
				(flags & LX_AT_SYMLINK_NOFOLLOW) == 0);
		}
		struct stat st;
		status_t status = vfs_stat_vnode(found.vnode, &st);
		if (status != B_OK)
			return renguin_encode(status);
		if ((mode & W_OK) != 0 && (found.flags & RENGUIN_MNT_RDONLY) != 0
			&& rofs_applies(st)) {
			return -LX_EROFS;
		}
		return renguin_encode(vfs_access_vnode(found.vnode, (int)mode));
	}

	char procPath[RENGUIN_PROC_PATH_MAX];
	int64 isProc = renguin_user_proc_path(dirfd, path, procPath,
		sizeof(procPath));
	if (isProc < 0)
		return isProc;
	if (isProc > 0)
		return renguin_proc_access(procPath, (int)mode);

	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	status_t status;
	uint64 hostPath = renguin_user_path(&scratch, path,
		RENGUIN_PATH_FOLLOW_LEAF, &status, dirfd);
	if (status == RENGUIN_STATUS_IN_PROC) {
		int64 result = proc_path_from_scratch(hostPath, procPath,
			sizeof(procPath));
		return result != 0 ? result : renguin_proc_access(procPath, (int)mode);
	}
	if (status != B_OK)
		return renguin_encode(status);

	return renguin_encode(_user_access(dirfd, (const char*)(addr_t)hostPath,
		(int)mode, (flags & LX_AT_EACCESS) != 0));
}


// #pragma mark - Directories


/*!	getdents64: Haiku's read_dir() fills the program's buffer with Haiku
	struct dirent records, which are larger than linux_dirent64 records for
	the same name (a 26-byte header versus 19). Each record is therefore
	converted in place, front to back; the write position never overtakes the
	read position. d_type is DT_UNKNOWN, which Linux allows and libc handles
	by calling stat().
*/
int64
renguin_sys_getdents64(int fd, uint64 buffer, uint64 count)
{
	if (count == 0)
		return -LX_EINVAL;
	if (!IS_USER_ADDRESS((addr_t)buffer)
		|| !IS_USER_ADDRESS((addr_t)(buffer + count - 1))) {
		return -LX_EFAULT;
	}
	if (count > 64 * 1024)
		count = 64 * 1024;

	int64 procResult;
	if (renguin_proc_getdents(fd, buffer, count, &procResult))
		return procResult;

	ssize_t entries = _user_read_dir(fd, (struct dirent*)(addr_t)buffer,
		(size_t)count, 0x7fffffff);
	if (entries < 0) {
		if (entries == B_BUFFER_OVERFLOW)
			return -LX_EINVAL;		// buffer too small for one entry
		return renguin_encode(entries);
	}

	uint8* record = (uint8*)malloc(sizeof(struct dirent) + B_FILE_NAME_LENGTH
		+ 8);
	if (record == NULL)
		return -LX_ENOMEM;
	MemoryDeleter recordDeleter(record);

	const size_t haikuHeader = offsetof(struct dirent, d_name);
	const size_t linuxHeader = offsetof(linux_dirent64, d_name);

	uint64 readPos = 0;
	uint64 writePos = 0;
	for (ssize_t i = 0; i < entries; i++) {
		// Read the Haiku record's header to learn its length.
		struct dirent header;
		if (readPos + haikuHeader > count
			|| user_memcpy(&header, (void*)(addr_t)(buffer + readPos),
				haikuHeader) != B_OK) {
			return -LX_EFAULT;
		}
		size_t haikuLength = header.d_reclen;
		if (haikuLength <= haikuHeader || readPos + haikuLength > count
			|| haikuLength > sizeof(struct dirent) + B_FILE_NAME_LENGTH) {
			break;
		}
		if (user_memcpy(record, (void*)(addr_t)(buffer + readPos),
				haikuLength) != B_OK) {
			return -LX_EFAULT;
		}
		const char* name = (const char*)record + haikuHeader;
		size_t nameLength = strnlen(name, haikuLength - haikuHeader);

		size_t linuxLength = (linuxHeader + nameLength + 1 + 7) & ~(size_t)7;
		uint8 linuxRecord[sizeof(linux_dirent64) + B_FILE_NAME_LENGTH + 8];
		if (linuxLength > sizeof(linuxRecord))
			break;
		memset(linuxRecord, 0, linuxLength);
		linux_dirent64* entry = (linux_dirent64*)linuxRecord;
		entry->d_ino = header.d_ino;
		entry->d_off = (int64)(i + 1);
		entry->d_reclen = (uint16)linuxLength;
		entry->d_type = LX_DT_UNKNOWN;
		memcpy(linuxRecord + linuxHeader, name, nameLength);

		if (user_memcpy((void*)(addr_t)(buffer + writePos), linuxRecord,
				linuxLength) != B_OK) {
			return -LX_EFAULT;
		}
		writePos += linuxLength;
		readPos += haikuLength;
	}
	return writePos;
}


/*!	R19: getdents(), the old call with struct linux_dirent: the same
	records as getdents64() but d_type in the record's last byte, after the
	name's NUL and padding. A linux_dirent record of a name is exactly as
	long as the linux_dirent64 one (both 8-byte aligned, 19 or 18 bytes of
	header plus 1 or 2 after the name), so the getdents64() records are
	rewritten in place.
*/
int64
renguin_sys_getdents(int fd, uint64 buffer, uint64 count)
{
	int64 total = renguin_sys_getdents64(fd, buffer, count);
	if (total <= 0)
		return total;

	uint8* records = (uint8*)malloc(total);
	if (records == NULL)
		return -LX_ENOMEM;
	MemoryDeleter recordsDeleter(records);
	if (user_memcpy(records, (void*)(addr_t)buffer, total) != B_OK)
		return -LX_EFAULT;

	const size_t header64 = offsetof(linux_dirent64, d_name);	// 19
	const size_t header = 8 + 8 + 2;	// d_ino, d_off, d_reclen
	for (int64 position = 0; position < total; ) {
		linux_dirent64* entry = (linux_dirent64*)(records + position);
		uint16 length = entry->d_reclen;
		if (length < header64 + 1 || position + length > total)
			return -LX_EFAULT;
		uint8 type = entry->d_type;
		// the name (NUL included) one byte to the left, d_type at the end
		memmove(records + position + header, records + position + header64,
			length - header64);
		records[position + length - 1] = type;
		position += length;
	}

	if (user_memcpy((void*)(addr_t)buffer, records, total) != B_OK)
		return -LX_EFAULT;
	return total;
}


int64
renguin_sys_getcwd(uint64 buffer, uint64 size)
{
	if (renguin_ns_active()) {
		// R3a: the working directory's path inside the namespace
		PathBuffer cwd;
		if (cwd.path == NULL)
			return -LX_ENOMEM;
		int64 length = renguin_ns_getcwd(cwd.path, B_PATH_NAME_LENGTH);
		if (length < 0)
			return length;
		if ((uint64)length > size)
			return -LX_ERANGE;
		if (renguin_copy_out(buffer, cwd.path, length) != B_OK)
			return -LX_EFAULT;
		return length;
	}

	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	uint64 userCwd = renguin_scratch_alloc(&scratch, B_PATH_NAME_LENGTH);
	if (userCwd == 0)
		return -LX_EFAULT;

	status_t status = _user_getcwd((char*)(addr_t)userCwd, B_PATH_NAME_LENGTH);
	if (status != B_OK)
		return renguin_encode(status);

	PathBuffer cwd;
	if (cwd.path == NULL)
		return -LX_ENOMEM;
	if (user_strlcpy(cwd.path, (const char*)(addr_t)userCwd,
			B_PATH_NAME_LENGTH) < 0) {
		return -LX_EFAULT;
	}
	renguin_host_to_linux_path(cwd.path);

	// The raw syscall returns the length including the NUL.
	size_t length = strlen(cwd.path) + 1;
	if (length > size)
		return -LX_ERANGE;
	if (renguin_copy_out(buffer, cwd.path, length) != B_OK)
		return -LX_EFAULT;
	return length;
}


int64
renguin_sys_chdir(uint64 path)
{
	if (renguin_ns_active()) {
		// R3a: the directory the walk found, by vnode
		NamespacePath found(LX_AT_FDCWD, path, RENGUIN_NS_FOLLOW);
		if (found.status != B_OK)
			return renguin_encode(found.status);
		if (found.in_proc)
			return -LX_EACCES;		// /proc directories have no node
		struct stat st;
		status_t status = vfs_stat_vnode(found.vnode, &st);
		if (status != B_OK)
			return renguin_encode(status);
		if (!S_ISDIR(st.st_mode))
			return -LX_ENOTDIR;
		status = vfs_access_vnode(found.vnode, X_OK);
		if (status != B_OK)
			return renguin_encode(status);
		// PR #108 review, third round: a kernel descriptor (a number in the
		// team's table can be given to another description in between)
		int fd = vfs_open_vnode_any(found.vnode, O_RDONLY | O_CLOEXEC, true);
		if (fd < 0)
			return renguin_encode(fd);
		// security review of R3a: the mount it was entered through goes
		// with it, as Linux's fs->pwd.mnt
		status = renguin_ns_set_cwd(fd, found.flags | RENGUIN_MNT_KNOWN,
			true);
		_kern_close(fd);
		if (status == B_OK)
			renguin_fs_share_changed();
		return renguin_encode(status);
	}

	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	status_t status;
	uint64 hostPath = renguin_user_path(&scratch, path,
		RENGUIN_PATH_FOLLOW_LEAF, &status);
	if (status != B_OK)
		return renguin_encode(status);
	status = _user_setcwd(-1, (const char*)(addr_t)hostPath);
	if (status == B_OK)
		renguin_fs_share_changed();
	return renguin_encode(status);
}


int64
renguin_sys_fchdir(int fd)
{
	// batch 20 (LTP fchdir02): a negative descriptor is EBADF; Haiku's
	// _user_setcwd() takes it for "no descriptor" and answers B_BAD_VALUE
	if (fd < 0)
		return -LX_EBADF;
	status_t status;
	if (renguin_ns_active()) {
		// the descriptor's mount goes with it (security review of R3a); the
		// directory and its flags from one lookup of the number (PR #108
		// review, third round)
		int pinned = renguin_pin_fd(fd);
		if (pinned < 0)
			return renguin_encode(pinned);
		status = renguin_ns_set_cwd(pinned,
			renguin_fd_mount_flags(pinned, true), true);
		_kern_close(pinned);
	} else
		status = _user_setcwd(fd, NULL);
	// R6: a clone(CLONE_FS) relative sees it too (fsshare.cpp)
	if (status == B_OK)
		renguin_fs_share_changed();
	return renguin_encode(status);
}


/*!	The directory FD of a /proc directory is really open on a placeholder
	directory: nothing may be created or changed relative to it.
*/
bool
renguin_proc_dirfd_refused(int dirfd)
{
	return dirfd != LX_AT_FDCWD && renguin_proc_is_dir_fd(dirfd);
}


int64
renguin_sys_mkdirat(int dirfd, uint64 path, uint64 mode)
{
	if (renguin_proc_dirfd_refused(dirfd))
		return -LX_EACCES;
	if (renguin_ns_active()) {
		// R3a: one name in the directory the walk found
		NamespacePath found(dirfd, path, RENGUIN_NS_PARENT);
		if (found.status != B_OK)
			return renguin_encode(found.status);
		if (found.in_proc)
			return -LX_EACCES;
		if (found.leaf_special || found.vnode != NULL || found.leaf_mounted)
			return -LX_EEXIST;
		if (found.dir == NULL)
			return -LX_ENOENT;
		if ((found.dir_flags & RENGUIN_MNT_RDONLY) != 0)
			return renguin_ns_rofs_error(found.dir_flags);
		int kernelDir = renguin_ns_dir_fd(&found);
		if (kernelDir < 0)
			return renguin_encode(kernelDir);
		status_t status = _kern_create_dir(kernelDir, found.name,
			(int)(mode & 07777 & ~renguin_current_umask()));
		_kern_close(kernelDir);
		return renguin_encode(status);
	}
	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	status_t status;
	uint64 hostPath = renguin_user_path(&scratch, path,
		RENGUIN_PATH_MAY_CREATE, &status, dirfd);
	if (status != B_OK)
		return renguin_encode(status);
	if (renguin_creates_shadow(dirfd, hostPath))
		return -LX_EEXIST;		// Haiku's /boot (path.cpp)
	return renguin_encode(_user_create_dir(dirfd,
		(const char*)(addr_t)hostPath,
		(int)(mode & 07777 & ~renguin_current_umask())));
}


int64
renguin_sys_unlinkat(int dirfd, uint64 path, uint64 flags)
{
	if ((flags & ~(uint64)LX_AT_REMOVEDIR) != 0)
		return -LX_EINVAL;
	if (renguin_proc_dirfd_refused(dirfd))
		return -LX_EACCES;

	if (renguin_ns_active()) {
		// R3a: one name in the directory the walk found. Linux asks for
		// write access to the mount before it looks the name up
		// (do_unlinkat()): EROFS first; a mount point is EBUSY.
		NamespacePath found(dirfd, path, RENGUIN_NS_PARENT);
		if (found.status != B_OK)
			return renguin_encode(found.status);
		if (found.in_proc)
			return -LX_EACCES;
		if (found.leaf_special || found.dir == NULL)
			return (flags & LX_AT_REMOVEDIR) != 0 ? -LX_EBUSY : -LX_EISDIR;
		if ((found.dir_flags & RENGUIN_MNT_RDONLY) != 0)
			return renguin_ns_rofs_error(found.dir_flags);
		if (found.leaf_mounted)
			return -LX_EBUSY;
		if (found.vnode == NULL)
			return -LX_ENOENT;
		// re-review of PR #109, N3: /dev/shm's sticky bit here too
		if (renguin_dev_shm_sticky_denied_vnode(found.vnode))
			return -LX_EPERM;
		int kernelDir = renguin_ns_dir_fd(&found);
		if (kernelDir < 0)
			return renguin_encode(kernelDir);
		status_t status = (flags & LX_AT_REMOVEDIR) != 0
			? _kern_remove_dir(kernelDir, found.name)
			: _kern_unlink(kernelDir, found.name);
		_kern_close(kernelDir);
		return renguin_encode(status);
	}

	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	status_t status;
	uint64 hostPath = renguin_user_path(&scratch, path, 0, &status, dirfd);
	if (status != B_OK)
		return renguin_encode(status);

	// R6 (review of PR #109, finding 5): /dev/shm's sticky bit
	if (renguin_dev_shm_sticky_denied(dirfd, hostPath))
		return -LX_EPERM;
	if ((flags & LX_AT_REMOVEDIR) != 0) {
		return renguin_encode(_user_remove_dir(dirfd,
			(const char*)(addr_t)hostPath));
	}
	return renguin_encode(_user_unlink(dirfd, (const char*)(addr_t)hostPath));
}


int64
renguin_sys_renameat(int olddirfd, uint64 oldpath, int newdirfd,
	uint64 newpath)
{
	if (renguin_proc_dirfd_refused(olddirfd)
		|| renguin_proc_dirfd_refused(newdirfd)) {
		return -LX_EACCES;
	}
	if (renguin_ns_active()) {
		// R3a: one name in each directory the walks found; both in one
		// mount (EXDEV, as Linux across mounts), which must be writable;
		// mount points stay (EBUSY)
		NamespacePath from(olddirfd, oldpath, RENGUIN_NS_PARENT);
		if (from.status != B_OK)
			return renguin_encode(from.status);
		NamespacePath to(newdirfd, newpath, RENGUIN_NS_PARENT);
		if (to.status != B_OK)
			return renguin_encode(to.status);
		if (from.in_proc || to.in_proc)
			return -LX_EXDEV;
		if (from.leaf_special || to.leaf_special || from.dir == NULL
			|| to.dir == NULL) {
			return -LX_EBUSY;
		}
		if (from.dir_mount_id != to.dir_mount_id)
			return -LX_EXDEV;
		if ((from.dir_flags & RENGUIN_MNT_RDONLY) != 0)
			return renguin_ns_rofs_error(from.dir_flags);
		if (from.vnode == NULL && !from.leaf_mounted)
			return -LX_ENOENT;
		if (from.leaf_mounted || to.leaf_mounted)
			return -LX_EBUSY;
		// re-review of PR #109, N3: /dev/shm's sticky bit here too, for
		// the name moved and one it would replace
		if (renguin_dev_shm_sticky_denied_vnode(from.vnode)
			|| renguin_dev_shm_sticky_denied_vnode(to.vnode)) {
			return -LX_EPERM;
		}
		int kernelFrom = renguin_ns_dir_fd(&from);
		if (kernelFrom < 0)
			return renguin_encode(kernelFrom);
		int kernelTo = renguin_ns_dir_fd(&to);
		if (kernelTo < 0) {
			_kern_close(kernelFrom);
			return renguin_encode(kernelTo);
		}
		status_t status = _kern_rename(kernelFrom, from.name, kernelTo,
			to.name);
		_kern_close(kernelFrom);
		_kern_close(kernelTo);
		return renguin_encode(status);
	}
	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	status_t status;
	uint64 hostOld = renguin_user_path(&scratch, oldpath, 0, &status,
		olddirfd);
	if (status != B_OK)
		return renguin_encode(status);
	uint64 hostNew = renguin_user_path(&scratch, newpath,
		RENGUIN_PATH_MAY_CREATE, &status, newdirfd);
	if (status != B_OK)
		return renguin_encode(status);
	if (renguin_creates_shadow(newdirfd, hostNew))
		return -LX_EEXIST;
	// R6 (review of PR #109, finding 5): /dev/shm's sticky bit, for the
	// name moved and a name it would replace
	if (renguin_dev_shm_sticky_denied(olddirfd, hostOld)
		|| renguin_dev_shm_sticky_denied(newdirfd, hostNew)) {
		return -LX_EPERM;
	}
	return renguin_encode(_user_rename(olddirfd, (const char*)(addr_t)hostOld,
		newdirfd, (const char*)(addr_t)hostNew));
}


int64
renguin_sys_fsync(int fd)
{
	// batch 20 (LTP fdatasync02): Linux's vfs_fsync_range() answers EINVAL
	// for a file without an fsync operation: character devices, pipes and
	// sockets. Haiku synced nothing there and answered 0. Its errors come
	// first, as Linux's fdget() does: an O_PATH descriptor is EBADF
	// (libc-mountns2 "opath").
	// A socket has no fsync operation in Haiku (B_FILE_ERROR): EINVAL too.
	status_t status = _user_fsync(fd, false);
	struct stat st;
	bool special = vfs_read_stat(fd, NULL, false, &st, false) == B_OK
		&& (S_ISCHR(st.st_mode) || S_ISFIFO(st.st_mode)
			|| S_ISSOCK(st.st_mode));
	if (status == B_FILE_ERROR && special && S_ISSOCK(st.st_mode))
		return -LX_EINVAL;
	if (status != B_OK)
		return renguin_encode(status);
	return special ? -LX_EINVAL : 0;
}


int64
renguin_sys_ftruncate(int fd, int64 length)
{
	if (length < 0)
		return -LX_EINVAL;

	// Haiku truncates through write_stat(B_STAT_SIZE), as libroot's
	// ftruncate() does.
	struct stat st;
	memset(&st, 0, sizeof(st));
	st.st_size = length;

	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	uint64 userStat = renguin_scratch_put(&scratch, &st, sizeof(st));
	if (userStat == 0)
		return -LX_EFAULT;
	return renguin_encode(_user_write_stat(fd, NULL, false,
		(const struct stat*)(addr_t)userStat, sizeof(st), B_STAT_SIZE));
}


// #pragma mark - Descriptors


int64
renguin_sys_dup(int fd)
{
	return renguin_encode(_user_dup(fd));
}


int64
renguin_sys_dup3(int oldfd, int newfd, uint64 flags, bool isDup2)
{
	if (isDup2) {
		if (oldfd == newfd) {
			// dup2(fd, fd) checks fd and returns it.
			status_t status = _user_fcntl(oldfd, F_GETFD, 0);
			return status < 0 ? renguin_encode(status) : newfd;
		}
		flags = 0;
	} else {
		if (oldfd == newfd)
			return -LX_EINVAL;
		if ((flags & ~(uint64)LX_O_CLOEXEC) != 0)
			return -LX_EINVAL;
	}

	int haikuFlags = (flags & LX_O_CLOEXEC) != 0 ? O_CLOEXEC : 0;
	return renguin_encode(_user_dup2(oldfd, newfd, haikuFlags));
}


int64
renguin_sys_pipe2(uint64 fds, uint64 flags)
{
	if ((flags & ~(uint64)(LX_O_CLOEXEC | LX_O_NONBLOCK | LX_O_DIRECT)) != 0)
		return -LX_EINVAL;

	int haikuFlags = 0;
	if ((flags & LX_O_CLOEXEC) != 0)
		haikuFlags |= O_CLOEXEC;
	if ((flags & LX_O_NONBLOCK) != 0)
		haikuFlags |= O_NONBLOCK;
	// O_DIRECT (packet mode) is not supported; Haiku's FIFOs are streams.

	// The program's int[2] is passed straight through; _user_create_pipe()
	// checks it is a user address.
	return renguin_encode(_user_create_pipe((int*)(addr_t)fds, haikuFlags));
}


static int16
lock_type_to_haiku(int16 type)
{
	switch (type) {
		case LX_F_RDLCK:	return F_RDLCK;
		case LX_F_WRLCK:	return F_WRLCK;
		case LX_F_UNLCK:	return F_UNLCK;
		default:			return -1;
	}
}


static int16
lock_type_from_haiku(int16 type)
{
	switch (type) {
		case F_RDLCK:	return LX_F_RDLCK;
		case F_WRLCK:	return LX_F_WRLCK;
		default:		return LX_F_UNLCK;
	}
}


//! F_GETLK/F_SETLK/F_SETLKW. The struct layouts match; the l_type values do
//! not.
static int64
fcntl_lock(int fd, int haikuCommand, uint64 arg)
{
	linux_flock linuxLock;
	if (renguin_copy_in(&linuxLock, arg, sizeof(linuxLock)) != B_OK)
		return -LX_EFAULT;

	struct flock lock;
	memset(&lock, 0, sizeof(lock));
	lock.l_type = lock_type_to_haiku(linuxLock.l_type);
	if (lock.l_type < 0)
		return -LX_EINVAL;
	lock.l_whence = linuxLock.l_whence;
	lock.l_start = linuxLock.l_start;
	lock.l_len = linuxLock.l_len;
	lock.l_pid = linuxLock.l_pid;

	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	uint64 userLock = renguin_scratch_put(&scratch, &lock, sizeof(lock));
	if (userLock == 0)
		return -LX_EFAULT;

	status_t status = _user_fcntl(fd, haikuCommand, (size_t)userLock);
	if (status != B_OK)
		return renguin_encode(status);

	if (haikuCommand == F_GETLK) {
		if (user_memcpy(&lock, (void*)(addr_t)userLock, sizeof(lock)) != B_OK)
			return -LX_EFAULT;
		linuxLock.l_type = lock_type_from_haiku(lock.l_type);
		linuxLock.l_whence = lock.l_whence;
		linuxLock.l_start = lock.l_start;
		linuxLock.l_len = lock.l_len;
		linuxLock.l_pid = renguin_pid_view(lock.l_pid);	// R4 review
		if (renguin_copy_out(arg, &linuxLock, sizeof(linuxLock)) != B_OK)
			return -LX_EFAULT;
	}
	return 0;
}


int64
renguin_sys_fcntl(int fd, uint64 cmd, uint64 arg)
{
	switch (cmd) {
		case LX_F_DUPFD:
		case LX_F_DUPFD_CLOEXEC:
		{
			return renguin_encode(_user_fcntl(fd, cmd == LX_F_DUPFD
				? F_DUPFD : F_DUPFD_CLOEXEC, (size_t)arg));
		}

		case LX_F_GETFD:
			// FD_CLOEXEC is 1 on both systems.
			return renguin_encode(_user_fcntl(fd, F_GETFD, 0));
		case LX_F_SETFD:
			return renguin_encode(_user_fcntl(fd, F_SETFD,
				(arg & LX_FD_CLOEXEC) != 0 ? FD_CLOEXEC : 0));

		case LX_F_GETFL:
		{
			status_t flags = _user_fcntl(fd, F_GETFL, 0);
			if (flags < 0)
				return renguin_encode(flags);
			return (int64)open_flags_from_haiku(flags);
		}
		case LX_F_SETFL:
		{
			// Only O_APPEND and O_NONBLOCK can change; Haiku ignores the
			// rest, as Linux does.
			int haikuFlags = 0;
			if ((arg & LX_O_APPEND) != 0)
				haikuFlags |= O_APPEND;
			if ((arg & LX_O_NONBLOCK) != 0)
				haikuFlags |= O_NONBLOCK;
			return renguin_encode(_user_fcntl(fd, F_SETFL, haikuFlags));
		}

		case LX_F_GETLK:
			return fcntl_lock(fd, F_GETLK, arg);
		case LX_F_SETLK:
			return fcntl_lock(fd, F_SETLK, arg);
		case LX_F_SETLKW:
			return fcntl_lock(fd, F_SETLKW, arg);

		// Linux's open file description locks lock like POSIX ones here;
		// the difference (owned by the description, not the process)
		// matters only to programs sharing a file between their threads.
		case LX_F_OFD_GETLK:
			return fcntl_lock(fd, F_GETLK, arg);
		case LX_F_OFD_SETLK:
			return fcntl_lock(fd, F_SETLK, arg);
		case LX_F_OFD_SETLKW:
			return fcntl_lock(fd, F_SETLKW, arg);

		case LX_F_ADD_SEALS:
			return renguin_fcntl_seals(fd, true, arg);
		case LX_F_GET_SEALS:
			return renguin_fcntl_seals(fd, false, 0);

		// Pipe sizes: Haiku's pipes have a fixed buffer; Linux's default
		// size is reported and requests are accepted.
		case LX_F_GETPIPE_SZ:
		case LX_F_SETPIPE_SZ:
		{
			status_t flags = _user_fcntl(fd, F_GETFL, 0);
			if (flags < 0)
				return renguin_encode(flags);
			return 65536;
		}

		// SIGIO ownership: accepted, never signalled.
		case LX_F_SETOWN:
		case LX_F_SETSIG:
			return 0;
		case LX_F_GETOWN:
		case LX_F_GETSIG:
			return 0;

		default:
			return -LX_EINVAL;
	}
}
