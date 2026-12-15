/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * More file system calls: statx, statfs, permissions and ownership, times,
 * links, special files, truncate, sendfile, flock, sync, advice and
 * extended attributes.
 *
 * FreeBSD counterparts: sys/compat/linux/linux_file.c, linux_stats.c and
 * linux_xattr.c. Haiku changes permissions, owners, sizes and times through
 * one call, write_stat() with a mask of what to change (libroot's chmod(),
 * chown(), truncate() and utimensat() are built on it), so the Linux calls
 * map onto _user_write_stat() with a struct stat in user scratch space.
 */


#include "renguin.h"
#include "linux_defs.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <KernelExport.h>
#include <NodeMonitor.h>
#include <OS.h>
#include <fs_attr.h>
#include <fs_info.h>
#include <dirent.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <AutoDeleter.h>

#include <kernel.h>
#include <real_time_clock.h>
#include <syscalls.h>
#include <team.h>
#include <thread.h>
#include <vfs.h>


// *at() flags beyond those in linux_defs.h
#define LX_AT_SYMLINK_FOLLOW	0x400
#define LX_AT_STATX_SYNC_TYPE	0x6000

// statx (include/uapi/linux/stat.h)
#define LX_STATX_TYPE			0x0001
#define LX_STATX_MODE			0x0002
#define LX_STATX_NLINK			0x0004
#define LX_STATX_UID			0x0008
#define LX_STATX_GID			0x0010
#define LX_STATX_ATIME			0x0020
#define LX_STATX_MTIME			0x0040
#define LX_STATX_CTIME			0x0080
#define LX_STATX_INO			0x0100
#define LX_STATX_SIZE			0x0200
#define LX_STATX_BLOCKS			0x0400
#define LX_STATX_BASIC_STATS	0x07ff
#define LX_STATX_BTIME			0x0800
#define LX_STATX_MNT_ID			0x1000
#define LX_STATX_MNT_ID_UNIQUE	0x4000
#define LX_STATX__RESERVED		0x80000000U

// utimensat
#define LX_UTIME_NOW			((1L << 30) - 1)
#define LX_UTIME_OMIT			((1L << 30) - 2)

// statfs f_flags
#define LX_ST_RDONLY			0x0001
#define LX_ST_VALID				0x0020

// fallocate
#define LX_POSIX_FADV_NOREUSE	5

#define LX_S_IFMT				0170000
#define LX_S_IFSOCK				0140000
#define LX_S_IFREG				0100000
#define LX_S_IFBLK				0060000
#define LX_S_IFDIR				0040000
#define LX_S_IFCHR				0020000
#define LX_S_IFIFO				0010000


struct linux_statx_timestamp {
	int64	tv_sec;
	uint32	tv_nsec;
	int32	reserved;
};

struct linux_statx {
	uint32	stx_mask;
	uint32	stx_blksize;
	uint64	stx_attributes;
	uint32	stx_nlink;
	uint32	stx_uid;
	uint32	stx_gid;
	uint16	stx_mode;
	uint16	spare0;
	uint64	stx_ino;
	uint64	stx_size;
	uint64	stx_blocks;
	uint64	stx_attributes_mask;
	linux_statx_timestamp stx_atime;
	linux_statx_timestamp stx_btime;
	linux_statx_timestamp stx_ctime;
	linux_statx_timestamp stx_mtime;
	uint32	stx_rdev_major;
	uint32	stx_rdev_minor;
	uint32	stx_dev_major;
	uint32	stx_dev_minor;
	uint64	stx_mnt_id;
	uint32	stx_dio_mem_align;
	uint32	stx_dio_offset_align;
	uint64	spare3[12];
};
static_assert(sizeof(linux_statx) == 256, "Linux ABI");
static_assert(offsetof(linux_statx, stx_atime) == 0x40, "Linux ABI");
static_assert(offsetof(linux_statx, stx_rdev_major) == 0x80, "Linux ABI");

struct linux_statfs {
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
static_assert(sizeof(linux_statfs) == 120, "Linux ABI");


// #pragma mark - helpers


//! glibc's gnu_dev_major()/gnu_dev_minor(), so that makedev() of the two
//! gives back the st_dev that stat() reports.
static uint32
dev_major(uint64 device)
{
	return ((device >> 8) & 0xfff) | ((uint32)(device >> 32) & ~0xfffU);
}


static uint32
dev_minor(uint64 device)
{
	return (device & 0xff) | ((uint32)(device >> 12) & ~0xffU);
}


/*!	Changes what \a statMask selects of a path (or of \a fd if the path is
	empty and \a emptyPathOK) through _user_write_stat().
*/
/*!	R3a: what write_stat_at() does inside a mount namespace, for a path:
	the vnode the walk found, written by vnode. A read-only mount refuses
	it (EROFS) for files, directories and links.
*/
static int64
write_stat_in_namespace(int fd, uint64 path, bool traverse,
	const struct stat& st, int statMask)
{
	renguin_ns_path found;
	status_t status = renguin_ns_user_lookup(fd, path,
		traverse ? RENGUIN_NS_FOLLOW : 0, &found);
	if (status != B_OK)
		return renguin_encode(status);
	int64 result;
	struct stat current;
	if (found.in_proc)
		result = -LX_EPERM;
	else if ((status = vfs_stat_vnode(found.vnode, &current)) != B_OK)
		result = renguin_encode(status);
	else if ((found.flags & RENGUIN_MNT_RDONLY) != 0
		&& (S_ISREG(current.st_mode) || S_ISDIR(current.st_mode)
			|| S_ISLNK(current.st_mode))) {
		result = -LX_EROFS;
	} else if ((statMask & B_STAT_SIZE) != 0 && S_ISDIR(current.st_mode))
		result = -LX_EISDIR;
	else if ((statMask & B_STAT_SIZE) != 0
		&& (status = vfs_access_vnode(found.vnode, W_OK)) != B_OK) {
		result = renguin_encode(status);
	} else {
		result = renguin_encode(vfs_write_stat_vnode(found.vnode, &st,
			statMask));
	}
	renguin_ns_path_put(&found);
	return result;
}


static int64
write_stat_at(int fd, uint64 path, bool traverse, bool emptyPathOK,
	const struct stat& st, int statMask)
{
	if (renguin_proc_dirfd_refused(fd))
		return -LX_EACCES;
	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	uint64 userStat = renguin_scratch_put(&scratch, &st, sizeof(st));
	if (userStat == 0)
		return -LX_EFAULT;

	const char* hostPath = NULL;
	if (path != 0) {
		char first;
		if (renguin_copy_in(&first, path, 1) != B_OK)
			return -LX_EFAULT;
		if (first == '\0') {
			if (!emptyPathOK)
				return -LX_ENOENT;
		} else if (renguin_ns_active()) {
			return write_stat_in_namespace(fd, path, traverse, st, statMask);
		} else {
			status_t status;
			uint64 translated = renguin_user_path(&scratch, path,
				traverse ? RENGUIN_PATH_FOLLOW_LEAF : 0, &status, fd);
			if (status != B_OK)
				return renguin_encode(status);
			hostPath = (const char*)(addr_t)translated;
		}
	}
	// R3a: a descriptor opened through a read-only mount (its open file
	// description keeps the mount's flags) refuses metadata changes, as
	// Linux's mnt_want_write_file()
	// PR #108 review, third round: the check and the change on one open
	// file description (a kernel descriptor of it), never two lookups of
	// the number, which a sibling thread can dup2() another onto
	if (hostPath == NULL && fd != LX_AT_FDCWD) {
		int pinned = renguin_pin_fd(fd);
		if (pinned < 0)
			return renguin_encode(pinned);
		if ((renguin_fd_mount_flags(pinned, true) & RENGUIN_MNT_RDONLY)
				!= 0) {
			struct stat current;
			if (vfs_read_stat(pinned, NULL, false, &current, true) == B_OK
				&& (S_ISREG(current.st_mode) || S_ISDIR(current.st_mode))) {
				_kern_close(pinned);
				return -LX_EROFS;
			}
		}
		status_t status = _kern_write_stat(pinned, NULL, traverse, &st,
			sizeof(st), statMask);
		_kern_close(pinned);
		return renguin_encode(status);
	}
	if (hostPath == NULL && fd == LX_AT_FDCWD) {
		// futimens(AT_FDCWD) and friends mean the current directory
		renguin_scratch_init(&scratch);
		userStat = renguin_scratch_put(&scratch, &st, sizeof(st));
		hostPath = (const char*)(addr_t)renguin_scratch_put(&scratch, ".", 2);
		if (userStat == 0 || hostPath == NULL)
			return -LX_EFAULT;
	}

	return renguin_encode(_user_write_stat(fd, hostPath, traverse,
		(const struct stat*)(addr_t)userStat, sizeof(st), statMask));
}


// #pragma mark - statx


int64
renguin_sys_statx(int dirfd, uint64 path, uint64 flags, uint64 mask,
	uint64 buffer)
{
	if ((mask & LX_STATX__RESERVED) != 0)
		return -LX_EINVAL;
	if ((flags & ~(uint64)(LX_AT_SYMLINK_NOFOLLOW | LX_AT_EMPTY_PATH
			| LX_AT_NO_AUTOMOUNT | LX_AT_STATX_SYNC_TYPE)) != 0
		|| (flags & LX_AT_STATX_SYNC_TYPE) == LX_AT_STATX_SYNC_TYPE) {
		return -LX_EINVAL;
	}

	struct stat st;
	int32 mountID;
	int64 result = renguin_stat_at(dirfd, path,
		flags & (LX_AT_SYMLINK_NOFOLLOW | LX_AT_EMPTY_PATH), &st, &mountID);
	if (result != 0)
		return result;

	linux_statx out;
	memset(&out, 0, sizeof(out));
	out.stx_mask = LX_STATX_BASIC_STATS | LX_STATX_BTIME;
	out.stx_blksize = st.st_blksize;
	out.stx_nlink = st.st_nlink;
	out.stx_uid = renguin_linux_id(st.st_uid);
	out.stx_gid = renguin_linux_gid(st.st_gid);
	out.stx_mode = st.st_mode & 0177777;
	out.stx_ino = st.st_ino;
	out.stx_size = st.st_size;
	out.stx_blocks = st.st_blocks;
	struct timespec atime;
	renguin_linux_atime(st, &atime);
	out.stx_atime.tv_sec = atime.tv_sec;
	out.stx_atime.tv_nsec = atime.tv_nsec;
	out.stx_btime.tv_sec = st.st_crtim.tv_sec;
	out.stx_btime.tv_nsec = st.st_crtim.tv_nsec;
	out.stx_ctime.tv_sec = st.st_ctim.tv_sec;
	out.stx_ctime.tv_nsec = st.st_ctim.tv_nsec;
	out.stx_mtime.tv_sec = st.st_mtim.tv_sec;
	out.stx_mtime.tv_nsec = st.st_mtim.tv_nsec;
	// stat() reports the low 32 bits of the numbers (struct stat has
	// room for 64; keep the two calls consistent).
	out.stx_rdev_major = dev_major((uint32)st.st_rdev);
	out.stx_rdev_minor = dev_minor((uint32)st.st_rdev);
	out.stx_dev_major = dev_major((uint32)st.st_dev);
	out.stx_dev_minor = dev_minor((uint32)st.st_dev);
	// Batch 14: the mount ID (Flatpak's libglnx asks for STATX_MNT_ID or
	// STATX_MNT_ID_UNIQUE and fails with ENODATA without one). Every Haiku
	// volume is one mount, and Haiku does not reuse a volume's dev_t while
	// it runs, so the volume's dev_t + 1 (never 0) serves for both. It is
	// not mountinfo's first field (those count the listed volumes).
	out.stx_mnt_id = (uint64)st.st_dev + 1;
	if (mountID >= 0) {
		// R3a: inside a namespace, the mount's ID (mountinfo's first field)
		out.stx_mnt_id = (uint64)mountID;
	}
	out.stx_mask |= LX_STATX_MNT_ID;
	if ((mask & LX_STATX_MNT_ID_UNIQUE) != 0)
		out.stx_mask |= LX_STATX_MNT_ID_UNIQUE;

	if (renguin_copy_out(buffer, &out, sizeof(out)) != B_OK)
		return -LX_EFAULT;
	return 0;
}


// #pragma mark - statfs


static int64
fs_type_magic(const char* name)
{
	static const struct { const char* name; int64 magic; } kTypes[] = {
		{ "bfs", 0x42465331 },			// BEFS_SUPER_MAGIC
		{ "ext2", 0xef53 },				// EXT2/3/4_SUPER_MAGIC
		{ "ext3", 0xef53 },
		{ "ext4", 0xef53 },
		{ "fat", 0x4d44 },				// MSDOS_SUPER_MAGIC
		{ "ntfs", 0x5346544e },			// NTFS_SB_MAGIC
		{ "iso9660", 0x9660 },			// ISOFS_SUPER_MAGIC
		{ "udf", 0x15013346 },			// UDF_SUPER_MAGIC
		{ "nfs", 0x6969 },				// NFS_SUPER_MAGIC
		{ "nfs4", 0x6969 },
		{ "ramfs", 0x01021994 },		// TMPFS_MAGIC
		{ "devfs", 0x1373 },			// DEVFS_SUPER_MAGIC
		{ "rootfs", 0x01021994 },
		{ "btrfs", 0x9123683e },		// BTRFS_SUPER_MAGIC
		{ "xfs", 0x58465342 },			// XFS_SUPER_MAGIC
		{ "reiserfs", 0x52654973 },		// REISERFS_SUPER_MAGIC
	};
	for (size_t i = 0; i < B_COUNT_OF(kTypes); i++) {
		if (strcmp(name, kTypes[i].name) == 0)
			return kTypes[i].magic;
	}
	// packagefs and anything else: not a Linux file system type; Linux
	// tools print the number as unknown.
	int64 magic = 0;
	for (const char* p = name; *p != '\0' && p < name + 4; p++)
		magic = (magic << 8) | (uint8)*p;
	return magic;
}


static int64
statfs_device(dev_t device, uint64 buffer, uint64 mountFlags = 0)
{
	fs_info info;
	status_t status = _kern_read_fs_info(device, &info);
	if (status != B_OK)
		return renguin_encode(status);

	linux_statfs out;
	memset(&out, 0, sizeof(out));
	out.f_type = fs_type_magic(info.fsh_name);
	// R3b: a mount namespace's devpts and mqueue (ramfs volumes)
	switch (renguin_fs_kind_of_device(device)) {
		case RENGUIN_FS_DEVPTS:
			out.f_type = 0x1cd1;		// DEVPTS_SUPER_MAGIC
			break;
		case RENGUIN_FS_MQUEUE:
			out.f_type = 0x19800202;	// MQUEUE_MAGIC
			break;
	}
	out.f_bsize = info.block_size;
	out.f_frsize = info.block_size;
	out.f_blocks = info.total_blocks;
	out.f_bfree = info.free_blocks;
	out.f_bavail = info.free_blocks;
	out.f_files = info.total_nodes;
	out.f_ffree = info.free_nodes;
	out.f_fsid[0] = (int32)device;
	out.f_namelen = B_FILE_NAME_LENGTH - 1;
	out.f_flags = LX_ST_VALID
		| ((info.flags & B_FS_IS_READONLY) != 0 ? LX_ST_RDONLY : 0)
		| mountFlags;
	if (renguin_copy_out(buffer, &out, sizeof(out)) != B_OK)
		return -LX_EFAULT;
	return 0;
}


static int64
statfs_proc(uint64 buffer, uint64 mountFlags = 0, bool sysfs = false)
{
	linux_statfs out;
	memset(&out, 0, sizeof(out));
	// R5: /sys is Linux's sysfs (SYSFS_MAGIC)
	out.f_type = sysfs ? 0x62656572 : renguin_proc_super_magic();
	out.f_bsize = B_PAGE_SIZE;
	out.f_frsize = B_PAGE_SIZE;
	out.f_namelen = 255;
	out.f_flags = LX_ST_VALID | mountFlags;
	if (renguin_copy_out(buffer, &out, sizeof(out)) != B_OK)
		return -LX_EFAULT;
	return 0;
}


/*!	R3a: statfs() f_flags of a mount's RENGUIN_MNT_* flags (ST_* as
	Linux's flags_by_mnt()); relatime is the default of a namespace's
	mounts.
*/
static uint64
statfs_flags(uint32 mountFlags, bool inNamespace)
{
	uint64 flags = 0;
	if ((mountFlags & (RENGUIN_MNT_RDONLY | RENGUIN_MNT_NOCREATE))
			== RENGUIN_MNT_RDONLY) {
		// (R3b: devpts and mqueue only refuse new names; they are rw)
		flags |= LX_ST_RDONLY;
	}
	if ((mountFlags & RENGUIN_MNT_NOSUID) != 0)
		flags |= 0x0002;
	if ((mountFlags & RENGUIN_MNT_NODEV) != 0)
		flags |= 0x0004;
	if ((mountFlags & RENGUIN_MNT_NOEXEC) != 0)
		flags |= 0x0008;
	if (inNamespace)
		flags |= 0x1000;		// ST_RELATIME
	return flags;
}


int64
renguin_sys_statfs(uint64 path, uint64 buffer)
{
	if (renguin_ns_active()) {
		// R3a: the mount the walk found
		renguin_ns_path found;
		status_t status = renguin_ns_user_lookup(LX_AT_FDCWD, path,
			RENGUIN_NS_FOLLOW, &found);
		if (status != B_OK)
			return renguin_encode(status);
		int64 result;
		struct stat st;
		if (found.in_proc) {
			// R5: with the flags of the mount (bubblewrap's read-only
			// remounts keep the locked nosuid, nodev and noexec of /proc
			// and /sys mounts only if it sees them)
			result = renguin_proc_stat(found.proc_path, true, &st);
			if (result == 0) {
				result = statfs_proc(buffer, statfs_flags(found.flags, true),
					strncmp(found.proc_path, "/sys", 4) == 0
						&& (found.proc_path[4] == '/'
							|| found.proc_path[4] == '\0'));
			}
		} else if ((status = vfs_stat_vnode(found.vnode, &st)) != B_OK)
			result = renguin_encode(status);
		else {
			result = statfs_device(st.st_dev, buffer,
				statfs_flags(found.flags, true));
		}
		renguin_ns_path_put(&found);
		return result;
	}

	char procPath[RENGUIN_PROC_PATH_MAX];
	int64 isProc = renguin_user_proc_path(LX_AT_FDCWD, path, procPath,
		sizeof(procPath));
	if (isProc < 0)
		return isProc;
	if (isProc > 0) {
		struct stat st;
		int64 result = renguin_proc_stat(procPath, true, &st);
		return result != 0 ? result : statfs_proc(buffer);
	}

	struct stat st;
	int64 result = renguin_stat_at(LX_AT_FDCWD, path, 0, &st);
	if (result != 0)
		return result;
	return statfs_device(st.st_dev, buffer);
}


int64
renguin_sys_fstatfs(int fd, uint64 buffer)
{
	if (renguin_proc_is_dir_fd(fd) || renguin_proc_is_file_fd(fd))
		return statfs_proc(buffer);
	struct stat st;
	status_t status = vfs_read_stat(fd, NULL, false, &st, false);
	if (status != B_OK)
		return renguin_encode(status);
	// R3a: the flags of the mount the descriptor was opened through
	return statfs_device(st.st_dev, buffer,
		statfs_flags(renguin_fd_mount_flags(fd), renguin_ns_active()));
}


// #pragma mark - permissions and owners


int64
renguin_sys_fchmodat(int dirfd, uint64 path, uint64 mode, uint64 flags)
{
	if ((flags & ~(uint64)(LX_AT_SYMLINK_NOFOLLOW | LX_AT_EMPTY_PATH)) != 0)
		return -LX_EINVAL;
	struct stat st;
	memset(&st, 0, sizeof(st));
	st.st_mode = mode & 07777;
	return write_stat_at(dirfd, path,
		(flags & LX_AT_SYMLINK_NOFOLLOW) == 0,
		(flags & LX_AT_EMPTY_PATH) != 0, st, B_STAT_MODE);
}


int64
renguin_sys_fchmod(int fd, uint64 mode)
{
	if (fd == LX_AT_FDCWD)
		return -LX_EBADF;
	struct stat st;
	memset(&st, 0, sizeof(st));
	st.st_mode = mode & 07777;
	return write_stat_at(fd, 0, true, true, st, B_STAT_MODE);
}


int64
renguin_sys_fchownat(int dirfd, uint64 path, uint64 owner, uint64 group,
	uint64 flags)
{
	if ((flags & ~(uint64)(LX_AT_SYMLINK_NOFOLLOW | LX_AT_EMPTY_PATH)) != 0)
		return -LX_EINVAL;
	struct stat st;
	memset(&st, 0, sizeof(st));
	int mask = 0;
	// R2: an ID the user namespace does not map is EINVAL (chown_common())
	uint32 hostID;
	if ((uint32)owner != (uint32)-1) {
		if (!renguin_host_uid((uint32)owner, &hostID))
			return -LX_EINVAL;
		st.st_uid = (uid_t)hostID;
		mask |= B_STAT_UID;
	}
	if ((uint32)group != (uint32)-1) {
		if (!renguin_host_gid((uint32)group, &hostID))
			return -LX_EINVAL;
		st.st_gid = (gid_t)hostID;
		mask |= B_STAT_GID;
	}
	bool traverse = (flags & LX_AT_SYMLINK_NOFOLLOW) == 0;
	bool emptyPathOK = (flags & LX_AT_EMPTY_PATH) != 0;
	if (mask == 0) {
		// Nothing to change, but the file must exist.
		struct stat current;
		return renguin_stat_at(dirfd, path,
			flags & (LX_AT_SYMLINK_NOFOLLOW | LX_AT_EMPTY_PATH), &current);
	}
	return write_stat_at(dirfd, path, traverse, emptyPathOK, st, mask);
}


int64
renguin_sys_fchown(int fd, uint64 owner, uint64 group)
{
	if (fd == LX_AT_FDCWD)
		return -LX_EBADF;
	struct stat st;
	memset(&st, 0, sizeof(st));
	int mask = 0;
	// R2: an ID the user namespace does not map is EINVAL (chown_common())
	uint32 hostID;
	if ((uint32)owner != (uint32)-1) {
		if (!renguin_host_uid((uint32)owner, &hostID))
			return -LX_EINVAL;
		st.st_uid = (uid_t)hostID;
		mask |= B_STAT_UID;
	}
	if ((uint32)group != (uint32)-1) {
		if (!renguin_host_gid((uint32)group, &hostID))
			return -LX_EINVAL;
		st.st_gid = (gid_t)hostID;
		mask |= B_STAT_GID;
	}
	if (mask == 0) {
		struct stat current;
		status_t status = vfs_read_stat(fd, NULL, false, &current, false);
		return status == B_OK ? 0 : renguin_encode(status);
	}
	return write_stat_at(fd, 0, true, true, st, mask);
}


// #pragma mark - times


static bool
timespec_for(const linux_timespec& time, struct timespec* out, bool* _set)
{
	if (time.tv_nsec == LX_UTIME_OMIT) {
		*_set = false;
		return true;
	}
	*_set = true;
	if (time.tv_nsec == LX_UTIME_NOW) {
		bigtime_t now = real_time_clock_usecs();
		out->tv_sec = now / 1000000;
		out->tv_nsec = (now % 1000000) * 1000;
		return true;
	}
	if (time.tv_nsec < 0 || time.tv_nsec >= 1000000000)
		return false;
	out->tv_sec = time.tv_sec;
	out->tv_nsec = time.tv_nsec;
	return true;
}


static int64
set_times(int dirfd, uint64 path, const linux_timespec* times, uint64 flags)
{
	struct stat st;
	memset(&st, 0, sizeof(st));
	int mask = 0;
	linux_timespec now[2] = {
		{ 0, LX_UTIME_NOW }, { 0, LX_UTIME_NOW }
	};
	if (times == NULL)
		times = now;
	bool set;
	if (!timespec_for(times[0], &st.st_atim, &set))
		return -LX_EINVAL;
	if (set)
		mask |= B_STAT_ACCESS_TIME;
	if (!timespec_for(times[1], &st.st_mtim, &set))
		return -LX_EINVAL;
	if (set)
		mask |= B_STAT_MODIFICATION_TIME;

	bool traverse = (flags & LX_AT_SYMLINK_NOFOLLOW) == 0;
	if (mask == 0) {
		// Linux still checks the file (and fails for a bad one).
		struct stat current;
		if (path == 0) {
			status_t status = vfs_read_stat(dirfd, NULL, false, &current,
				false);
			return status == B_OK ? 0 : renguin_encode(status);
		}
		return renguin_stat_at(dirfd, path,
			flags & (LX_AT_SYMLINK_NOFOLLOW | LX_AT_EMPTY_PATH), &current);
	}
	// A null path (futimens) means dirfd itself.
	return write_stat_at(dirfd, path, traverse,
		path == 0 || (flags & LX_AT_EMPTY_PATH) != 0, st, mask);
}


int64
renguin_sys_utimensat(int dirfd, uint64 path, uint64 times, uint64 flags)
{
	if ((flags & ~(uint64)(LX_AT_SYMLINK_NOFOLLOW | LX_AT_EMPTY_PATH)) != 0)
		return -LX_EINVAL;
	if (path == 0 && dirfd == LX_AT_FDCWD)
		return -LX_EFAULT;
	linux_timespec values[2];
	if (times != 0
		&& renguin_copy_in(values, times, sizeof(values)) != B_OK) {
		return -LX_EFAULT;
	}
	return set_times(dirfd, path, times != 0 ? values : NULL, flags);
}


//! utimes() and futimesat(): microseconds; NULL means now.
int64
renguin_sys_futimesat(int dirfd, uint64 path, uint64 times)
{
	if (times == 0)
		return set_times(dirfd, path, NULL, 0);
	linux_timeval values[2];
	if (renguin_copy_in(values, times, sizeof(values)) != B_OK)
		return -LX_EFAULT;
	linux_timespec converted[2];
	for (int i = 0; i < 2; i++) {
		if (values[i].tv_usec < 0 || values[i].tv_usec >= 1000000)
			return -LX_EINVAL;
		converted[i].tv_sec = values[i].tv_sec;
		converted[i].tv_nsec = values[i].tv_usec * 1000;
	}
	return set_times(dirfd, path, converted, 0);
}


//! utime(): struct utimbuf { time_t actime, modtime; }; NULL means now.
int64
renguin_sys_utime(uint64 path, uint64 times)
{
	if (times == 0)
		return set_times(LX_AT_FDCWD, path, NULL, 0);
	int64 values[2];
	if (renguin_copy_in(values, times, sizeof(values)) != B_OK)
		return -LX_EFAULT;
	linux_timespec converted[2] = {
		{ values[0], 0 }, { values[1], 0 }
	};
	return set_times(LX_AT_FDCWD, path, converted, 0);
}


// #pragma mark - links and special files


/*!	Batch 11: hard links on volumes without them (BFS). Linux packages
	carry hard links (tzdata's aliased zones: "failed to extract
	usr/share/zoneinfo/...: Not supported" made "apk add" end with an
	error); with the switch "hardlink_copy" (on) the new name gets a copy
	of the file instead: contents, mode, owner, times and BFS attributes.
	The two names are separate files afterwards (a change to one is not
	seen through the other; st_nlink stays 1); COVERAGE.md says so.
	Regular files only. Logged once per program.
*/
static bool sHardlinkCopy = true;


void
renguin_hardlink_settings(bool copy)
{
	sHardlinkCopy = copy;
}


static status_t
copy_instead_of_link(renguin_scratch* scratch, int oldDirFD, uint64 hostOld,
	bool follow, int newDirFD, uint64 hostNew, int kernelNewDir = -1,
	const char* kernelNewName = NULL)
{
	int source = _user_open(oldDirFD, (const char*)(addr_t)hostOld,
		O_RDONLY | (follow ? 0 : O_NOTRAVERSE), 0);
	if (source < 0)
		return source;
	struct stat st;
	uint64 userStat = renguin_scratch_alloc(scratch, sizeof(st));
	status_t status = userStat == 0 ? B_NO_MEMORY
		: _user_read_stat(source, NULL, false, (struct stat*)(addr_t)userStat,
			sizeof(st));
	if (status == B_OK)
		status = renguin_copy_in(&st, userStat, sizeof(st));
	if (status == B_OK && !S_ISREG(st.st_mode))
		status = B_NOT_SUPPORTED;
	if (status != B_OK) {
		dprintf("renguin: hard link copy: source stat: %s\n",
			strerror(status));
		_user_close(source);
		return status;
	}
	// PR #108 review, third round: inside a namespace the copy is made in
	// the directory the walk found (a kernel descriptor of it), never
	// through a number of the team's table that a sibling thread can give
	// to another directory, of a read-only mount, in between
	int target = kernelNewDir >= 0
		? _kern_open(kernelNewDir, kernelNewName, O_WRONLY | O_CREAT | O_EXCL,
			st.st_mode & 07777)
		: _user_open(newDirFD, (const char*)(addr_t)hostNew,
			O_WRONLY | O_CREAT | O_EXCL, st.st_mode & 07777);
	if (kernelNewDir >= 0 && target >= 0)
		target = renguin_install_kernel_fd(target, true);
	if (target < 0) {
		_user_close(source);
		return target;
	}

	const size_t kChunk = 8192;
	uint64 buffer = renguin_scratch_alloc(scratch, kChunk);
	if (buffer == 0)
		status = B_NO_MEMORY;
	while (status == B_OK) {
		ssize_t bytes = _user_read(source, -1, (void*)(addr_t)buffer, kChunk);
		if (bytes < 0)
			status = bytes;
		if (bytes <= 0)
			break;
		ssize_t written = _user_write(target, -1, (void*)(addr_t)buffer,
			bytes);
		if (written != bytes)
			status = written < 0 ? written : B_IO_ERROR;
	}

	// BFS attributes
	int attributes = status == B_OK ? _user_open_attr_dir(source, NULL, true)
		: -1;
	if (attributes >= 0) {
		uint64 entry = renguin_scratch_alloc(scratch,
			sizeof(struct dirent) + B_ATTR_NAME_LENGTH);
		uint64 info = renguin_scratch_alloc(scratch, sizeof(attr_info));
		while (entry != 0 && info != 0 && _user_read_dir(attributes,
				(struct dirent*)(addr_t)entry,
				sizeof(struct dirent) + B_ATTR_NAME_LENGTH, 1) == 1) {
			const char* name = ((struct dirent*)(addr_t)entry)->d_name;
			attr_info attribute;
			if (_user_stat_attr(source, name, (attr_info*)(addr_t)info)
					!= B_OK
				|| renguin_copy_in(&attribute, info, sizeof(attribute))
					!= B_OK) {
				continue;
			}
			for (off_t pos = 0; pos < attribute.size; pos += kChunk) {
				size_t length = min_c((off_t)kChunk, attribute.size - pos);
				ssize_t bytes = _user_read_attr(source, name, pos,
					(void*)(addr_t)buffer, length);
				if (bytes <= 0)
					break;
				_user_write_attr(target, name, attribute.type, pos,
					(void*)(addr_t)buffer, bytes);
			}
		}
		_user_close(attributes);
	}

	// owner and times last (writing changed the modification time)
	if (status == B_OK) {
		uint64 userStat = renguin_scratch_put(scratch, &st, sizeof(st));
		if (userStat != 0) {
			_user_write_stat(target, NULL, false, (struct stat*)(addr_t)userStat,
				sizeof(st), B_STAT_UID | B_STAT_GID | B_STAT_ACCESS_TIME
					| B_STAT_MODIFICATION_TIME);
		}
	}
	_user_close(source);
	_user_close(target);
	if (status != B_OK)
		_user_unlink(newDirFD, (const char*)(addr_t)hostNew);
	return status;
}


/*!	R3a: link() inside a mount namespace: the old name's directory and
	entry, and the new one's, from the walks; one mount (EXDEV), writable
	(EROFS). The hard-link copy of BFS works on the two directories' own
	descriptors and names.
*/
static int64
link_in_namespace(int oldDirFD, uint64 oldPath, int newDirFD,
	uint64 newPath, bool follow)
{
	renguin_ns_path from;
	status_t status = renguin_ns_user_lookup(oldDirFD, oldPath,
		follow ? RENGUIN_NS_FOLLOW : 0, &from);
	if (status != B_OK)
		return renguin_encode(status);
	renguin_ns_path to;
	status = renguin_ns_user_lookup(newDirFD, newPath, RENGUIN_NS_PARENT, &to);
	if (status != B_OK) {
		renguin_ns_path_put(&from);
		return renguin_encode(status);
	}
	struct Putter {
		renguin_ns_path* a;
		renguin_ns_path* b;
		~Putter() { renguin_ns_path_put(a); renguin_ns_path_put(b); }
	} putter = { &from, &to };

	if (from.in_proc || to.in_proc)
		return -LX_EXDEV;
	if (from.dir == NULL || from.name[0] == '\0')
		return -LX_EXDEV;		// a mount root has no name to link
	if (to.leaf_special || to.dir == NULL)
		return -LX_EEXIST;
	if (from.dir_mount_id != to.dir_mount_id)
		return -LX_EXDEV;
	if ((to.dir_flags & RENGUIN_MNT_RDONLY) != 0)
		return renguin_ns_rofs_error(to.dir_flags);
	if (to.vnode != NULL || to.leaf_mounted)
		return -LX_EEXIST;

	int kernelFrom = renguin_ns_dir_fd(&from);
	if (kernelFrom < 0)
		return renguin_encode(kernelFrom);
	int kernelTo = renguin_ns_dir_fd(&to);
	if (kernelTo < 0) {
		_kern_close(kernelFrom);
		return renguin_encode(kernelTo);
	}
	status = _kern_create_link(kernelTo, to.name, kernelFrom, from.name,
		false);
	_kern_close(kernelFrom);
	_kern_close(kernelTo);
	if (status != B_READ_ONLY_DEVICE && status != B_NOT_SUPPORTED
		&& status != B_UNSUPPORTED && status != ENOTSUP) {
		return renguin_encode(status);
	}
	if (!sHardlinkCopy)
		return -LX_EPERM;

	// the copy: read through the team's own descriptor of the source's
	// directory, made in the target's through a kernel descriptor
	int userFrom = vfs_open_vnode_any(from.dir, O_RDONLY | O_CLOEXEC, false);
	int userTo = userFrom >= 0 ? renguin_ns_dir_fd(&to) : -1;
	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	uint64 oldName = renguin_scratch_put(&scratch, from.name,
		strlen(from.name) + 1);
	uint64 newName = renguin_scratch_put(&scratch, to.name,
		strlen(to.name) + 1);
	if (userFrom < 0 || userTo < 0 || oldName == 0 || newName == 0)
		status = userFrom < 0 ? userFrom : userTo < 0 ? userTo : B_BAD_ADDRESS;
	else {
		status = copy_instead_of_link(&scratch, userFrom, oldName, false,
			-1, newName, userTo, to.name);
	}
	if (userFrom >= 0)
		_user_close(userFrom);
	if (userTo >= 0)
		_kern_close(userTo);
	return status == B_OK ? 0 : status == B_NOT_SUPPORTED ? -LX_EPERM
		: renguin_encode(status);
}


int64
renguin_sys_linkat(int oldDirFD, uint64 oldPath, int newDirFD,
	uint64 newPath, uint64 flags)
{
	if ((flags & ~(uint64)(LX_AT_SYMLINK_FOLLOW | LX_AT_EMPTY_PATH)) != 0)
		return -LX_EINVAL;
	if ((flags & LX_AT_EMPTY_PATH) != 0)
		return -LX_ENOENT;		// linking an FD needs CAP_DAC_READ_SEARCH
	if (renguin_proc_dirfd_refused(oldDirFD)
		|| renguin_proc_dirfd_refused(newDirFD)) {
		return -LX_EACCES;
	}
	bool follow = (flags & LX_AT_SYMLINK_FOLLOW) != 0;

	if (renguin_ns_active())
		return link_in_namespace(oldDirFD, oldPath, newDirFD, newPath, follow);

	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	status_t status;
	uint64 hostOld = renguin_user_path(&scratch, oldPath,
		follow ? RENGUIN_PATH_FOLLOW_LEAF : 0, &status, oldDirFD);
	if (status != B_OK)
		return renguin_encode(status);
	uint64 hostNew = renguin_user_path(&scratch, newPath,
		RENGUIN_PATH_MAY_CREATE, &status, newDirFD);
	if (status != B_OK)
		return renguin_encode(status);
	if (renguin_creates_shadow(newDirFD, hostNew))
		return -LX_EEXIST;

	// Haiku's argument order: the new link first, then what it links to.
	status = _user_create_link(newDirFD, (const char*)(addr_t)hostNew,
		oldDirFD, (const char*)(addr_t)hostOld, follow);
	if (status == B_READ_ONLY_DEVICE || status == B_NOT_SUPPORTED
		|| status == B_UNSUPPORTED || status == ENOTSUP) {
		// Haiku says this both for a read-only volume and for a file system
		// without hard links (BFS: B_NOT_SUPPORTED); Linux says EPERM for
		// the latter.
		char* oldPath = (char*)malloc(B_PATH_NAME_LENGTH);
		fs_info* info = (fs_info*)malloc(sizeof(fs_info));
		struct stat st;
		bool readOnly = oldPath != NULL && info != NULL
			&& user_strlcpy(oldPath, (const char*)(addr_t)hostOld,
				B_PATH_NAME_LENGTH) >= 0
			&& vfs_read_stat(oldDirFD, oldPath, follow, &st, false) == B_OK
			&& _kern_read_fs_info(st.st_dev, info) == B_OK
			&& (info->flags & B_FS_IS_READONLY) != 0;
		free(oldPath);
		free(info);
		if (!readOnly) {
			if (!sHardlinkCopy)
				return -LX_EPERM;
			status = copy_instead_of_link(&scratch, oldDirFD, hostOld,
				follow, newDirFD, hostNew);
			if (status == B_OK) {
				Team* team = thread_get_current_thread()->team;
				static team_id sLastLogged = -1;
				if (sLastLogged != team->id) {
					sLastLogged = team->id;
					dprintf("renguin: team %" B_PRId32 " (%s): hard link "
						"made as a copy (the volume has no hard links)\n",
						team->id, team->Name());
				}
				return 0;
			}
			dprintf("renguin: hard link copy failed: %s\n", strerror(status));
			return status == B_NOT_SUPPORTED ? -LX_EPERM
				: renguin_encode(status);
		}
	}
	return renguin_encode(status);
}


/*!	R3a: a symbolic link (\a linkTarget) or a FIFO (\a fifoMode) as one
	new name in the directory the walk found.
*/
static int64
create_in_namespace(int dirfd, uint64 path, const char* linkTarget,
	uint32 fifoMode)
{
	renguin_ns_path found;
	status_t status = renguin_ns_user_lookup(dirfd, path, RENGUIN_NS_PARENT,
		&found);
	if (status != B_OK)
		return renguin_encode(status);
	int64 result;
	if (found.in_proc)
		result = -LX_EACCES;
	else if (found.leaf_special || found.vnode != NULL || found.leaf_mounted)
		result = -LX_EEXIST;
	else if (found.dir == NULL)
		result = -LX_ENOENT;
	else if ((found.dir_flags & RENGUIN_MNT_RDONLY) != 0)
		result = renguin_ns_rofs_error(found.dir_flags);
	else {
		if (linkTarget == NULL) {
			// a FIFO: a special node made in the directory itself
			struct vnode* fifo;
			status = vfs_create_special_node_at(found.dir, found.name, NULL,
				S_IFIFO | (fifoMode & S_IUMSK), 0, NULL, &fifo);
			if (status == B_OK)
				vfs_put_vnode(fifo);
			result = renguin_encode(status);
		} else {
			int kernelDir = renguin_ns_dir_fd(&found);
			if (kernelDir < 0)
				result = renguin_encode(kernelDir);
			else {
				status = _kern_create_symlink(kernelDir, found.name,
					linkTarget, 0777);
				_kern_close(kernelDir);
				result = renguin_encode(status);
			}
		}
	}
	renguin_ns_path_put(&found);
	return result;
}


int64
renguin_sys_symlinkat(uint64 target, int dirfd, uint64 path)
{
	// The target is stored as given: it is interpreted when the link is
	// followed, by whoever follows it.
	char first;
	if (renguin_copy_in(&first, target, 1) != B_OK)
		return -LX_EFAULT;
	if (first == '\0')
		return -LX_ENOENT;
	if (renguin_proc_dirfd_refused(dirfd))
		return -LX_EACCES;

	if (renguin_ns_active()) {
		// R3a: one name in the directory the walk found
		char* linkTarget = (char*)malloc(B_PATH_NAME_LENGTH);
		if (linkTarget == NULL)
			return -LX_ENOMEM;
		MemoryDeleter linkTargetDeleter(linkTarget);
		ssize_t length = renguin_copy_string_in(linkTarget, target,
			B_PATH_NAME_LENGTH);
		if (length < 0)
			return renguin_encode(length);
		return create_in_namespace(dirfd, path, linkTarget, 0);
	}

	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	status_t status;
	uint64 hostPath = renguin_user_path(&scratch, path,
		RENGUIN_PATH_MAY_CREATE, &status, dirfd);
	if (status != B_OK)
		return renguin_encode(status);
	if (renguin_creates_shadow(dirfd, hostPath))
		return -LX_EEXIST;
	return renguin_encode(_user_create_symlink(dirfd,
		(const char*)(addr_t)hostPath, (const char*)(addr_t)target, 0777));
}


int64
renguin_sys_mknodat(int dirfd, uint64 path, uint64 mode, uint64 device)
{
	if (renguin_proc_dirfd_refused(dirfd))
		return -LX_EACCES;
	uint32 type = mode & LX_S_IFMT;
	uint32 permissions = mode & 07777 & ~renguin_current_umask();

	switch (type) {
		case 0:
		case LX_S_IFREG:
		{
			int64 fd = renguin_sys_openat(dirfd, path,
				LX_O_CREAT | LX_O_EXCL | LX_O_WRONLY | LX_O_CLOEXEC,
				mode & 07777);
			if (fd < 0)
				return fd;
			_user_close((int)fd);
			return 0;
		}
		case LX_S_IFIFO:
		{
			if (renguin_ns_active())
				return create_in_namespace(dirfd, path, NULL, permissions);
			renguin_scratch scratch;
			renguin_scratch_init(&scratch);
			status_t status;
			uint64 hostPath = renguin_user_path(&scratch, path,
				RENGUIN_PATH_MAY_CREATE, &status, dirfd);
			if (status != B_OK)
				return renguin_encode(status);
			if (renguin_creates_shadow(dirfd, hostPath))
				return -LX_EEXIST;
			return renguin_encode(_user_create_fifo(dirfd,
				(const char*)(addr_t)hostPath, permissions));
		}
		case LX_S_IFCHR:
		case LX_S_IFBLK:
		case LX_S_IFSOCK:
			// Haiku's devices live in devfs only, and sockets are created by
			// bind().
			return -LX_EPERM;
		case LX_S_IFDIR:
			return -LX_EPERM;
		default:
			return -LX_EINVAL;
	}
}


int64
renguin_sys_truncate(uint64 path, int64 length)
{
	if (length < 0)
		return -LX_EINVAL;
	struct stat st;
	memset(&st, 0, sizeof(st));
	st.st_size = length;
	return write_stat_at(LX_AT_FDCWD, path, true, false, st, B_STAT_SIZE);
}


// #pragma mark - descriptor operations


//! The FD must be open; advice for pipes fails as on Linux.
static int64
check_seekable(int fd)
{
	struct stat st;
	status_t status = vfs_read_stat(fd, NULL, false, &st, false);
	if (status != B_OK)
		return renguin_encode(status);
	if (S_ISFIFO(st.st_mode) || S_ISSOCK(st.st_mode))
		return -LX_ESPIPE;
	return 0;
}


int64
renguin_sys_fadvise64(int fd, int64 offset, int64 length, uint64 advice)
{
	int64 result = check_seekable(fd);
	if (result != 0)
		return result;
	if (advice > LX_POSIX_FADV_NOREUSE)
		return -LX_EINVAL;
	return 0;		// advice only
}


int64
renguin_sys_readahead(int fd, int64 offset, uint64 count)
{
	struct stat st;
	status_t status = vfs_read_stat(fd, NULL, false, &st, false);
	if (status != B_OK)
		return renguin_encode(status);
	if (!S_ISREG(st.st_mode))
		return -LX_EINVAL;
	return 0;
}


/*!	fallocate(): mode 0 (posix_fallocate()) and FALLOC_FL_KEEP_SIZE.
	Renga (2026-11-14): file systems without a preallocate hook (the one
	memfds live on, /var/shared_memory) answered B_UNSUPPORTED, so musl's
	posix_fallocate() failed with EOPNOTSUPP and weston-simple-shm could
	not make its first buffer. Then mode 0 grows the file to offset + length
	with ftruncate() (seals apply: F_SEAL_GROW gives EPERM, as on Linux),
	which is what posix_fallocate() promises: the range can be written
	without growing the file. FALLOC_FL_KEEP_SIZE only reserves space,
	which Haiku's file systems do on write: it is accepted, the size stays.
	PUNCH_HOLE, ZERO_RANGE and the others stay EOPNOTSUPP.
*/
#define LX_FALLOC_FL_KEEP_SIZE	0x01

int64
renguin_sys_fallocate(int fd, uint64 mode, int64 offset, int64 length)
{
	if (offset < 0 || length <= 0)
		return -LX_EINVAL;
	if (mode != 0 && mode != LX_FALLOC_FL_KEEP_SIZE)
		return -LX_EOPNOTSUPP;		// PUNCH_HOLE, ZERO_RANGE, ...
	// batch 20 (LTP fallocate02): a descriptor not open for writing is
	// EBADF (vfs_fallocate()'s FMODE_WRITE check); KEEP_SIZE answered 0
	int openMode = _user_fcntl(fd, F_GETFL, 0);
	if (openMode < 0)
		return renguin_encode(openMode);
	if ((openMode & O_ACCMODE) == O_RDONLY)
		return -LX_EBADF;

	struct stat st;
	status_t status = vfs_read_stat(fd, NULL, false, &st, false);
	if (status != B_OK)
		return renguin_encode(status);
	if (S_ISDIR(st.st_mode))
		return -LX_EISDIR;
	if (!S_ISREG(st.st_mode))
		return -LX_ENODEV;
	if (offset > INT64_MAX - length)
		return -LX_EFBIG;

	if (mode == LX_FALLOC_FL_KEEP_SIZE)
		return 0;

	status = _user_preallocate(fd, offset, length);
	if (status == B_UNSUPPORTED || status == B_NOT_SUPPORTED) {
		if (st.st_size >= offset + length)
			return 0;
		return renguin_sys_ftruncate(fd, offset + length);
	}
	return renguin_encode(status);
}


int64
renguin_sys_sync()
{
	_user_sync();
	return 0;
}


int64
renguin_sys_syncfs(int fd)
{
	struct stat st;
	status_t status = vfs_read_stat(fd, NULL, false, &st, false);
	if (status != B_OK)
		return renguin_encode(status);
	_user_sync();
	return 0;
}


int64
renguin_sys_flock(int fd, uint64 operation)
{
	// LOCK_SH/EX/NB/UN have the same values on both systems.
	return renguin_encode(_user_flock(fd, (int)operation));
}


/*!	sendfile: copies through a bounce buffer in user scratch space. Linux
	reads from \a offset if given (and updates it), else from the file
	position.
*/
// #pragma mark - R19: splice, tee, vmsplice


#define LX_SPLICE_F_ALL		0x0f	// MOVE, NONBLOCK, MORE, GIFT


//! Whether \a fd is a pipe (or FIFO); a negative Haiku error if no fd.
static status_t
fd_is_pipe(int fd)
{
	struct stat st;
	status_t status = vfs_read_stat(fd, NULL, false, &st, false);
	if (status != B_OK)
		return status;
	return S_ISFIFO(st.st_mode) ? 1 : 0;
}


/*!	R19: splice() by copying, as Renga has no pipe buffers to move pages
	between. One end must be a pipe (EINVAL otherwise, and for both ends on
	the same pipe), a pipe end takes no offset (ESPIPE). Like Linux, one
	call moves what one read gives (up to 64 KiB), so a pipe is read once
	and the call never blocks again for more; callers loop. Labelled: the
	flags are accepted but SPLICE_F_NONBLOCK does not make the pipe side
	non-blocking (the descriptors' own O_NONBLOCK does); if the output
	takes less than was read from a pipe, the rest is lost (a file or
	socket output takes all of a blocking write).
*/
int64
renguin_sys_splice(int inFD, uint64 inOffsetAddress, int outFD,
	uint64 outOffsetAddress, uint64 length, uint32 flags)
{
	if ((flags & ~(uint32)LX_SPLICE_F_ALL) != 0)
		return -LX_EINVAL;

	status_t inPipe = fd_is_pipe(inFD);
	status_t outPipe = fd_is_pipe(outFD);
	if (inPipe < 0 || outPipe < 0)
		return -LX_EBADF;
	if (!inPipe && !outPipe)
		return -LX_EINVAL;
	if ((inPipe && inOffsetAddress != 0) || (outPipe && outOffsetAddress != 0))
		return -LX_ESPIPE;
	if (inPipe && outPipe) {
		struct stat inStat, outStat;
		if (vfs_read_stat(inFD, NULL, false, &inStat, false) == B_OK
			&& vfs_read_stat(outFD, NULL, false, &outStat, false) == B_OK
			&& inStat.st_dev == outStat.st_dev
			&& inStat.st_ino == outStat.st_ino) {
			return -LX_EINVAL;
		}
	}
	if (length == 0)
		return 0;

	off_t inPosition = -1;
	off_t outPosition = -1;
	if (inOffsetAddress != 0) {
		int64 offset;
		if (renguin_copy_in(&offset, inOffsetAddress, sizeof(offset)) != B_OK)
			return -LX_EFAULT;
		if (offset < 0)
			return -LX_EINVAL;
		inPosition = offset;
	}
	if (outOffsetAddress != 0) {
		int64 offset;
		if (renguin_copy_in(&offset, outOffsetAddress, sizeof(offset))
				!= B_OK) {
			return -LX_EFAULT;
		}
		if (offset < 0)
			return -LX_EINVAL;
		outPosition = offset;
	}

	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	size_t chunk = 64 * 1024;
	uint64 bounce = 0;
	while (chunk >= 512
		&& (bounce = renguin_scratch_alloc(&scratch, chunk)) == 0) {
		chunk /= 4;
	}
	if (bounce == 0)
		return -LX_EFAULT;

	size_t want = min_c(chunk, (size_t)min_c(length, (uint64)0x7ffff000));
	ssize_t got = _user_read(inFD, inPosition, (void*)(addr_t)bounce, want);
	if (got <= 0)
		return renguin_encode(got);

	ssize_t put = 0;
	status_t error = B_OK;
	while (put < got) {
		ssize_t written = _user_write(outFD,
			outPosition >= 0 ? outPosition + put : -1,
			(const void*)(addr_t)(bounce + put), got - put);
		if (written <= 0) {
			error = written < 0 ? written : B_IO_ERROR;
			break;
		}
		put += written;
	}
	if (put < got && !inPipe && inPosition < 0) {
		// give back what was read from the file position but not written
		_user_seek(inFD, put - got, SEEK_CUR);
	}

	if (inOffsetAddress != 0) {
		int64 offset = inPosition + put;
		if (renguin_copy_out(inOffsetAddress, &offset, sizeof(offset))
				!= B_OK) {
			return -LX_EFAULT;
		}
	}
	if (outOffsetAddress != 0) {
		int64 offset = outPosition + put;
		if (renguin_copy_out(outOffsetAddress, &offset, sizeof(offset))
				!= B_OK) {
			return -LX_EFAULT;
		}
	}
	if (put > 0) {
		renguin_cancel_restart();
		return put;
	}
	return renguin_encode(error);
}


/*!	R19: tee() duplicates a pipe's data into another pipe without
	consuming it, which needs a look at a pipe's buffer without reading it;
	Haiku's pipes offer none. Two pipes: ENOSYS (refused on purpose; its
	few users fall back to splice() or read() and write()). Anything else:
	EINVAL, as on Linux.
*/
int64
renguin_sys_tee(int inFD, int outFD, uint64 length, uint32 flags)
{
	if ((flags & ~(uint32)LX_SPLICE_F_ALL) != 0)
		return -LX_EINVAL;
	status_t inPipe = fd_is_pipe(inFD);
	status_t outPipe = fd_is_pipe(outFD);
	if (inPipe < 0 || outPipe < 0)
		return -LX_EBADF;
	if (!inPipe || !outPipe)
		return -LX_EINVAL;
	return -LX_ENOSYS;
}


/*!	R19: vmsplice() as writev() into a pipe's write end, or readv() from its
	read end (Linux's copy fallback; SPLICE_F_GIFT changes nothing). A
	descriptor that is no pipe is EBADF, as on Linux.
*/
int64
renguin_sys_vmsplice(int fd, uint64 iov, uint64 count, uint32 flags)
{
	if ((flags & ~(uint32)LX_SPLICE_F_ALL) != 0)
		return -LX_EINVAL;
	status_t pipe = fd_is_pipe(fd);
	if (pipe <= 0)
		return -LX_EBADF;
	int openMode = _user_fcntl(fd, F_GETFL, 0);
	if (openMode < 0)
		return renguin_encode(openMode);
	switch (openMode & O_ACCMODE) {
		case O_WRONLY:
			return renguin_sys_writev(fd, iov, count);
		case O_RDONLY:
			return renguin_sys_readv(fd, iov, count);
		default:
			return -LX_EBADF;
	}
}


int64
renguin_sys_sendfile(int outFD, int inFD, uint64 offsetAddress, uint64 count)
{
	off_t position = -1;
	if (offsetAddress != 0) {
		int64 offset;
		if (renguin_copy_in(&offset, offsetAddress, sizeof(offset)) != B_OK)
			return -LX_EFAULT;
		if (offset < 0)
			return -LX_EINVAL;
		position = offset;
	}
	if (count > 0x7ffff000)
		count = 0x7ffff000;		// MAX_RW_COUNT

	renguin_scratch scratch;
	renguin_scratch_init(&scratch);
	// A bounce buffer on the stack, smaller if the stack has little room.
	size_t kChunk = 16 * 1024;
	uint64 bounce = 0;
	while (kChunk >= 512
		&& (bounce = renguin_scratch_alloc(&scratch, kChunk)) == 0) {
		kChunk /= 4;
	}
	if (bounce == 0)
		return -LX_EFAULT;

	int64 total = 0;
	status_t error = B_OK;
	while ((uint64)total < count) {
		size_t want = min_c(kChunk, (size_t)(count - total));
		ssize_t got = _user_read(inFD, position, (void*)(addr_t)bounce, want);
		if (got <= 0) {
			error = got;
			break;
		}
		ssize_t put = 0;
		while (put < got) {
			ssize_t written = _user_write(outFD, -1,
				(const void*)(addr_t)(bounce + put), got - put);
			if (written <= 0) {
				error = written < 0 ? written : B_IO_ERROR;
				break;
			}
			put += written;
		}
		total += put;
		if (position >= 0)
			position += put;
		if (put < got) {
			// The rest was read but not written: give it back if it came
			// from the file position.
			if (position < 0)
				_user_seek(inFD, put - got, SEEK_CUR);
			break;
		}
		if ((size_t)got < want)
			break;
	}

	if (offsetAddress != 0) {
		int64 offset = position;
		if (renguin_copy_out(offsetAddress, &offset, sizeof(offset)) != B_OK)
			return -LX_EFAULT;
	}
	if (total > 0) {
		// What was sent stays sent, even if a signal interrupted the rest.
		renguin_cancel_restart();
		return total;
	}
	return error < 0 ? renguin_encode(error) : 0;
}
