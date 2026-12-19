/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * Mount namespaces (batch 17, R3a; docs/design/renguin-security-model.md
 * section 4.3, rules 2.4 and 2.5).
 *
 * A team in the first mount table resolves paths as before (path.cpp): the
 * Linux root, falling through to Haiku's tree for what it lacks. A team in
 * any later table has a table of its own: a list of mounts, each a host
 * directory (or file) bound at a place in the namespace, or Renguin's /proc,
 * or Haiku's /dev under Linux names. Haiku has no bind mounts, so no Haiku
 * vnode stands for such a table: every path is walked here, one component
 * at a time, each a lookup of one name in one directory vnode
 * (vfs_entry_ref_to_vnode()), with links and ".." interpreted against the
 * table. The handlers then act on the vnode the walk found (open it,
 * stat it, write its stat) or on one entry name in the directory vnode it
 * found (unlink, rename, mkdir): nothing is turned back into a path string
 * and walked again. A rename of a component by another thread between two
 * steps changes what the next step finds, never where the walk may go: it
 * can only ever reach what the table shows.
 *
 * The walk keeps, beside each vnode, the mount it is in (Linux's struct
 * path: vfsmount and dentry):
 * - a directory that is a mount point of a mount in the table is crossed
 *   into that mount's root (the newest mount on it, as Linux's
 *   follow_mount());
 * - ".." at a mount's root goes to the mount point in the parent mount
 *   first; at the namespace's root it stays (Linux's follow_dotdot());
 * - ".." anywhere else is the file system's parent, and must stay inside
 *   the mount's root (Linux's path_connected(): a directory renamed out of
 *   a bind's subtree no longer leads up to it): the parent is checked by
 *   walking up to the root, or the walk fails with ENOENT;
 * - absolute links restart at the namespace's root; there is no fall-through
 *   to Haiku's tree, for absolute paths, link targets (/boot/system/...
 *   are host paths only in the first table), /tmp and /dev alike.
 *
 * A walk that starts at a descriptor or the working directory needs the
 * mount of that vnode, which Haiku's descriptors do not keep: it is the
 * mount whose root is the vnode's nearest ancestor (walked up by ".."). A
 * vnode under no mount of the table (a descriptor opened before unshare(),
 * or received from a team in another namespace) is its own root for "..":
 * the walk can go down from it, never up. **Deviation:** Linux lets such a
 * descriptor walk up its own namespace's tree. Failing closed keeps one
 * namespace's descriptor from leading another team out of its table; what
 * such a walk finds counts as read-only, nosuid, nodev and noexec. The
 * flags of the mount a descriptor was opened through (kept in its open
 * file description) and of the mount chdir() went through stay with a
 * walk from it while it is in that mount (security review of R3a), so a
 * second mount of the same directory with a nearer root does not lift them.
 *
 * Reuse (rule M-6): FreeBSD's nullfs (sys/fs/nullfs, BSD) is a stacking
 * file system with a vnode of its own per lower vnode: Haiku's bindfs
 * (src/add-ons/kernel/file_systems/bindfs) is the same design, global and
 * one mount at a time, and neither has per-process tables. FreeBSD's
 * Linuxulator mount handling (sys/compat/linux/linux_file.c, linux_mount())
 * translates mount(2) into the host's own global mounts and has no
 * namespaces (unshare is a stub, linux_dummy.c); NetBSD's compat_linux is
 * the same. gVisor (Apache-2.0, Go, user space) has per-namespace mount
 * trees in pkg/sentry/vfs (mount.go, resolving_path.go): its model of a
 * mount as (parent mount, mount point dentry) and its walk are the model
 * here, but no code of it fits a kernel module. The semantics are Linux
 * 6.1's, written from fs/namespace.c (path_mount(), do_loopback(),
 * do_reconfigure_mnt(), can_change_locked_flags(), lock_mnt_tree(),
 * copy_mnt_ns(), can_umount(), do_umount(), show_mountinfo() in
 * fs/proc_namespace.c), fs/namei.c (link_path_walk(), follow_dotdot(),
 * openat2's RESOLVE_* flags in nd_jump_root() and handle_dots()) and
 * fs/fhandle.c; no Linux code is copied.
 *
 * R3b adds the file systems a namespace mounts (mountfs.cpp: tmpfs,
 * devpts and mqueue as ramfs volumes no path reaches; proc as before),
 * mounts on /proc paths (point_proc: proc entries have no vnodes),
 * pivot_root(), MS_MOVE, chroot() with a root position per team (in its
 * membership record, by vnode), mount_too_revealing(), and the first
 * table's flags for descriptors from before unshare(). Reuse (M-6): see
 * mountfs.cpp; FreeBSD's Linuxulator has no pivot_root() and NetBSD's
 * compat_linux none either, so its semantics are Linux 6.1's pivot_root()
 * and do_move_mount() (fs/namespace.c), read, not copied.
 */


#include "renguin.h"
#include "linux_defs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <KernelExport.h>
#include <fs_info.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>

#include <AutoDeleter.h>
#include <fs/fd.h>
#include <kernel.h>
#include <syscalls.h>
#include <team.h>
#include <thread.h>
#include <util/AutoLock.h>
#include <util/atomic.h>
#include <vfs.h>


//#define TRACE_MOUNTNS
#ifdef TRACE_MOUNTNS
#	define TRACE(x...) dprintf("renguin mountns: " x)
#else
#	define TRACE(x...) ;
#endif


#define LX_CAP_SYS_CHROOT	18
#define LX_CAP_SYS_ADMIN	21

// mount(2) flags
#define LX_MS_RDONLY		0x00000001
#define LX_MS_NOSUID		0x00000002
#define LX_MS_NODEV			0x00000004
#define LX_MS_NOEXEC		0x00000008
#define LX_MS_SYNCHRONOUS	0x00000010
#define LX_MS_REMOUNT		0x00000020
#define LX_MS_MANDLOCK		0x00000040
#define LX_MS_DIRSYNC		0x00000080
#define LX_MS_NOSYMFOLLOW	0x00000100
#define LX_MS_NOATIME		0x00000400
#define LX_MS_NODIRATIME	0x00000800
#define LX_MS_BIND			0x00001000
#define LX_MS_MOVE			0x00002000
#define LX_MS_REC			0x00004000
#define LX_MS_SILENT		0x00008000
#define LX_MS_POSIXACL		0x00010000
#define LX_MS_UNBINDABLE	0x00020000
#define LX_MS_PRIVATE		0x00040000
#define LX_MS_SLAVE			0x00080000
#define LX_MS_SHARED		0x00100000
#define LX_MS_RELATIME		0x00200000
#define LX_MS_KERNMOUNT		0x00400000
#define LX_MS_I_VERSION		0x00800000
#define LX_MS_STRICTATIME	0x01000000
#define LX_MS_LAZYTIME		0x02000000
#define LX_MS_NOUSER		0x80000000
#define LX_MS_MGC_VAL		0xc0ed0000
#define LX_MS_MGC_MSK		0xffff0000

// umount2(2) flags
#define LX_MNT_FORCE		0x00000001
#define LX_MNT_DETACH		0x00000002
#define LX_MNT_EXPIRE		0x00000004
#define LX_UMOUNT_NOFOLLOW	0x00000008

// openat2(2)
#define LX_RESOLVE_NO_XDEV			0x01
#define LX_RESOLVE_NO_MAGICLINKS	0x02
#define LX_RESOLVE_NO_SYMLINKS		0x04
#define LX_RESOLVE_BENEATH			0x08
#define LX_RESOLVE_IN_ROOT			0x10
#define LX_RESOLVE_CACHED			0x20

// statfs() f_flags (ST_*)
#define LX_ST_RDONLY		0x0001
#define LX_ST_NOSUID		0x0002
#define LX_ST_NODEV			0x0004
#define LX_ST_NOEXEC		0x0008
#define LX_ST_NOATIME		0x0400
#define LX_ST_NODIRATIME	0x0800
#define LX_ST_RELATIME		0x1000

// A mount's flags: RENGUIN_MNT_* (renguin.h, the per-mount ones), then
// the atime ones and the locks (Linux's MNT_LOCK_*, MNT_LOCKED).
#define MNT_NOATIME			0x0010
#define MNT_NODIRATIME		0x0020
#define MNT_RELATIME		0x0040
#define MNT_ATIME_MASK		(MNT_NOATIME | MNT_NODIRATIME | MNT_RELATIME)
#define MNT_USER_SETTABLE	(RENGUIN_MNT_RDONLY | RENGUIN_MNT_NOSUID \
	| RENGUIN_MNT_NODEV | RENGUIN_MNT_NOEXEC | MNT_ATIME_MASK)
#define MNT_LOCK_RDONLY		0x0100
#define MNT_LOCK_NOSUID		0x0200
#define MNT_LOCK_NODEV		0x0400
#define MNT_LOCK_NOEXEC		0x0800
#define MNT_LOCK_ATIME		0x1000
#define MNT_LOCKED			0x2000

static const int kMaxLinks = 40;			// Linux's MAXSYMLINKS
static const int32 kMaxMounts = 4096;		// per namespace (ENOSPC beyond)
static const int kMaxUpward = 4096;			// ".." steps of one check
static const int32 kMaxNamespaces = 16384;	// as user namespaces
// Security review of R3a: what one user namespace (with the user
// namespaces below it, as Linux's ucounts charge every level) may hold:
// mount namespaces it owns, and mounts in their tables. Linux's defaults
// are user.max_mnt_namespaces (about threads-max / 2) and fs.mount-max
// (100000 per namespace); Renguin's are smaller, sized for bubblewrap
// and Flatpak (tens of mounts per sandbox), so that a confined team
// cannot fill kernel memory with tables. ENOSPC beyond, as on Linux.
static const int32 kMaxNamespacesPerOwner = 1024;
static const int32 kMaxMountsPerOwner = 65536;
static const int32 kMaxMountsTotal = 262144;	// in all tables
// Security review of R3a (rule 2.1, fail closed): a vnode under no mount
// of a namespace's table has no mount flags to take; it is treated as on
// a read-only, nosuid, nodev, noexec mount
#define UNDER_NO_MOUNT_FLAGS	(RENGUIN_MNT_RDONLY | RENGUIN_MNT_NOSUID \
	| RENGUIN_MNT_NODEV | RENGUIN_MNT_NOEXEC)
static const uint32 kInitInode = 0xeffffff8;	// PROC_MNT_INIT_INO
static const uint32 kFirstInode = 0xe8000000;
static const dev_t kNsfsDevice = (dev_t)0x6e736673;	// "nsfs"
static const int32 kFirstMountID = 0x10000;
	// first-table mount IDs are a volume's dev_t + 1 (procfs.cpp, statx)

enum mount_type {
	MOUNT_BIND = 0,		// a host directory or file
	MOUNT_DEV,			// Haiku's /dev, with the Linux names of path.cpp
	MOUNT_PROC			// Renguin's /proc (procfs.cpp)
};


/*!	One mount. The mount point is in the parent mount: a vnode (Linux's
	mount point dentry), or, for the mounts a copy of the first table
	brings (/boot, /dev, /proc, which the Linux root may lack), a name in
	the parent's root directory, or (R3b) a path in the parent when that is
	a /proc mount, whose entries have no vnodes.
*/
struct ns_mount {
	int32			id;
	int32			parent_id;		// -1: the namespace's root mount
	uint8			type;
	uint32			flags;
	struct vnode*	root;			// NULL for MOUNT_PROC
	dev_t			root_device;
	ino_t			root_node;
	bool			root_is_dir;
	struct vnode*	point;			// NULL: named, on a /proc path, or the
									// root mount
	dev_t			point_device;
	ino_t			point_node;
	char			point_name[8];	// "boot", "dev", "proc" (first_table())
	char*			point_proc;		// R3b: "/proc/..." in a MOUNT_PROC parent
	char*			path;			// where it was mounted (mountinfo)
	char*			fs_root;		// its root inside its volume (mountinfo);
									// for MOUNT_PROC, inside /proc ("/sys"),
									// or inside /sys for a sysfs one
	bool			sysfs;			// R5: a MOUNT_PROC mount of Renguin's
									// /sys (sysfs.cpp), not of /proc
	renguin_fs_instance* instance;	// R3b: the tmpfs, devpts or mqueue
									// volume the root is on (a reference)
};

/*!	A table: an immutable snapshot. A change makes a new table; a walk keeps
	a reference to the one it started with.
*/
struct ns_table {
	int32			refs;
	int32			count;
	ns_mount		mounts[0];
};

struct renguin_mntns {
	int32			refs;
	uint32			inode;
	renguin_userns*	owner;			// with a reference; NULL: the first
	mutex			lock;			// serializes changes of the table
	mutex			pivot_lock;		// R3b review: one pivot_root() at a time,
									// member updates included (taken
									// before lock)
	ns_table*		table;			// replaced under lock and sTableLock
	int32			generation;
	int32			charged_mounts;	// its table's count, charged to owner
	renguin_mntns*	live_next;
	renguin_mntns*	live_previous;
};

// Readers take a table reference under this lock (a spinlock would do; a
// mutex keeps it simple and is held for a few instructions).
static mutex sTableLock = MUTEX_INITIALIZER("renguin mount tables");
static mutex sCountLock = MUTEX_INITIALIZER("renguin mountns count");
static int32 sNamespaceCount = 0;
static renguin_mntns* sLiveList = NULL;
static uint32 sNextInode = kFirstInode;
static bool sInodesWrapped = false;
static int32 sNextMountID = kFirstMountID;
static int32 sNextGeneration = 1;


// #pragma mark - vnodes


static status_t
node_stat(struct vnode* vnode, struct stat* st)
{
	return vfs_stat_vnode(vnode, st);
}


static void
node_ref_of(struct vnode* vnode, dev_t* device, ino_t* node)
{
	vfs_vnode_to_node_ref(vnode, device, node);
}


static bool
same_node(struct vnode* a, struct vnode* b)
{
	if (a == NULL || b == NULL)
		return a == b;
	dev_t aDevice, bDevice;
	ino_t aNode, bNode;
	node_ref_of(a, &aDevice, &aNode);
	node_ref_of(b, &bDevice, &bNode);
	return aDevice == bDevice && aNode == bNode;
}


/*!	One lookup of one name in one directory, as Haiku's own walk does it
	(the directory's search permission, Haiku's own mount points crossed),
	never following a final link.
*/
static status_t
lookup_one(struct vnode* directory, const char* name, struct vnode** _vnode)
{
	dev_t device;
	ino_t node;
	node_ref_of(directory, &device, &node);
	return vfs_entry_ref_to_vnode(device, node, name, _vnode);
}


//! The file system's parent of the directory \a vnode, with a reference.
static status_t
parent_of(struct vnode* vnode, struct vnode** _parent)
{
	return lookup_one(vnode, "..", _parent);
}


/*!	Whether \a vnode is \a root or below it, walking up by "..". Fails
	closed: false after kMaxUpward steps.
*/
static bool
is_below(struct vnode* vnode, struct vnode* root)
{
	if (same_node(vnode, root))
		return true;
	vfs_acquire_vnode(vnode);
	struct vnode* current = vnode;
	bool below = false;
	for (int i = 0; i < kMaxUpward; i++) {
		struct vnode* parent;
		if (parent_of(current, &parent) != B_OK)
			break;
		bool top = same_node(parent, current);
		vfs_put_vnode(current);
		current = parent;
		if (same_node(current, root)) {
			below = true;
			break;
		}
		if (top)
			break;
	}
	vfs_put_vnode(current);
	return below;
}


// #pragma mark - tables


static ns_table*
table_new(int32 count)
{
	ns_table* table = (ns_table*)calloc(1,
		sizeof(ns_table) + count * sizeof(ns_mount));
	if (table == NULL)
		return NULL;
	table->refs = 1;
	table->count = 0;
	return table;
}


static void
mount_free_contents(ns_mount& mount)
{
	if (mount.root != NULL)
		vfs_put_vnode(mount.root);
	if (mount.point != NULL)
		vfs_put_vnode(mount.point);
	free(mount.path);
	free(mount.fs_root);
	free(mount.point_proc);
	mount.root = mount.point = NULL;
	mount.path = mount.fs_root = mount.point_proc = NULL;
	if (mount.instance != NULL)
		renguin_fs_instance_put(mount.instance);
	mount.instance = NULL;
}


static void
table_put(ns_table* table)
{
	if (table == NULL || atomic_add(&table->refs, -1) != 1)
		return;
	for (int32 i = 0; i < table->count; i++)
		mount_free_contents(table->mounts[i]);
	free(table);
}


//! Copies \a from into \a to (empty), with references and strings of its
//! own. False when out of memory (\a to is left empty).
static bool
mount_copy(ns_mount& to, const ns_mount& from)
{
	to = from;
	to.path = strdup(from.path != NULL ? from.path : "");
	to.fs_root = strdup(from.fs_root != NULL ? from.fs_root : "/");
	to.point_proc = from.point_proc != NULL ? strdup(from.point_proc) : NULL;
	if (to.path == NULL || to.fs_root == NULL
		|| (from.point_proc != NULL && to.point_proc == NULL)) {
		free(to.path);
		free(to.fs_root);
		free(to.point_proc);
		to.path = to.fs_root = to.point_proc = NULL;
		to.root = to.point = NULL;
		to.instance = NULL;
		return false;
	}
	if (to.root != NULL)
		vfs_acquire_vnode(to.root);
	if (to.point != NULL)
		vfs_acquire_vnode(to.point);
	renguin_fs_instance_acquire(to.instance);
	return true;
}


/*!	A copy of \a from with room for \a extra more mounts, leaving out the
	mounts \a skip says (NULL: none).
*/
static ns_table*
table_copy(const ns_table* from, int32 extra, const bool* skip = NULL)
{
	ns_table* table = table_new(from->count + extra);
	if (table == NULL)
		return NULL;
	for (int32 i = 0; i < from->count; i++) {
		if (skip != NULL && skip[i])
			continue;
		if (!mount_copy(table->mounts[table->count], from->mounts[i])) {
			table_put(table);
			return NULL;
		}
		table->count++;
	}
	return table;
}


static int32
index_of(const ns_table* table, int32 id)
{
	for (int32 i = 0; i < table->count; i++) {
		if (table->mounts[i].id == id)
			return i;
	}
	return -1;
}


//! R3b: the namespace's root mount (the one without a parent), or -1.
static int32
root_index(const ns_table* table)
{
	for (int32 i = 0; i < table->count; i++) {
		if (table->mounts[i].parent_id < 0)
			return i;
	}
	return -1;
}


/*!	R3b: the /proc path of a MOUNT_PROC mount's root: "/proc", or below it
	for a bind of a /proc directory. R5: "/sys", or below it, for a sysfs
	one (procfs.cpp hands /sys paths to sysfs.cpp).
*/
static void
proc_base(const ns_mount& mount, char* out, size_t size)
{
	const char* top = mount.sysfs ? "/sys" : "/proc";
	if (mount.fs_root == NULL || strcmp(mount.fs_root, "/") == 0)
		strlcpy(out, top, size);
	else
		snprintf(out, size, "%s%s", top, mount.fs_root);
}


/*!	R5: whether the generated path \a procPath is below /sys (a sysfs
	path) rather than /proc; its length of that top in *_topLength.
*/
static bool
is_sys_path(const char* procPath, size_t* _topLength)
{
	bool sys = strncmp(procPath, "/sys", 4) == 0
		&& (procPath[4] == '/' || procPath[4] == '\0');
	*_topLength = sys ? 4 : 5;
	return sys;
}


/*!	R3b: the newest mount on the /proc path \a procPath of the MOUNT_PROC
	mount \a parent; -1: none.
*/
static int32
proc_mount_on(const ns_table* table, int32 parent, const char* procPath)
{
	if (parent < 0)
		return -1;
	int32 parentID = table->mounts[parent].id;
	for (int32 i = table->count - 1; i >= 0; i--) {
		const ns_mount& mount = table->mounts[i];
		if (mount.parent_id == parentID && mount.point_proc != NULL
			&& strcmp(mount.point_proc, procPath) == 0) {
			return i;
		}
	}
	return -1;
}


//! R3b: the kind of file system a mount shows (RENGUIN_FS_*), or -1.
static int32
mount_kind(const ns_mount& mount)
{
	return mount.instance != NULL ? renguin_fs_instance_kind(mount.instance)
		: -1;
}


static int32
new_mount_id()
{
	return atomic_add(&sNextMountID, 1);
}


//! The table of \a ns, with a reference (and its generation).
static ns_table*
get_table(renguin_mntns* ns, int32* _generation = NULL)
{
	MutexLocker locker(sTableLock);
	ns_table* table = ns->table;
	atomic_add(&table->refs, 1);
	if (_generation != NULL)
		*_generation = ns->generation;
	return table;
}


static status_t charge(renguin_userns* owner, int32 namespaces,
	int32 mounts);


/*!	Publishes \a table as \a ns's (which takes the reference); the caller
	holds ns->lock. ENOSPC (and \a table put) when the mounts it adds are
	beyond the owner's limits.
*/
static status_t
set_table(renguin_mntns* ns, ns_table* table)
{
	status_t status = charge(ns->owner, 0, table->count - ns->charged_mounts);
	if (status != B_OK) {
		table_put(table);
		return status;
	}
	ns->charged_mounts = table->count;
	ns_table* old;
	{
		MutexLocker locker(sTableLock);
		old = ns->table;
		ns->table = table;
		ns->generation = atomic_add(&sNextGeneration, 1);
	}
	table_put(old);
	return B_OK;
}


/*!	The mount whose mount point is (\a parent, \a vnode): the newest one,
	which covers the others (Linux's lookup_mnt() finds the last one
	mounted). -1: none.
*/
static int32
mount_on(const ns_table* table, int32 parent, struct vnode* vnode)
{
	if (parent < 0 || vnode == NULL)
		return -1;
	int32 parentID = table->mounts[parent].id;
	dev_t device;
	ino_t node;
	node_ref_of(vnode, &device, &node);
	for (int32 i = table->count - 1; i >= 0; i--) {
		const ns_mount& mount = table->mounts[i];
		if (mount.parent_id == parentID && mount.point != NULL
			&& mount.point_device == device && mount.point_node == node) {
			return i;
		}
	}
	return -1;
}


//! Whether any mount of \a table has \a vnode for its mount point.
static bool
is_mount_point(const ns_table* table, struct vnode* vnode)
{
	dev_t device;
	ino_t node;
	node_ref_of(vnode, &device, &node);
	for (int32 i = 0; i < table->count; i++) {
		const ns_mount& mount = table->mounts[i];
		if (mount.point != NULL && mount.point_device == device
			&& mount.point_node == node) {
			return true;
		}
	}
	return false;
}


//! The mount named \a name in \a parent's root directory, or -1.
static int32
mount_named(const ns_table* table, int32 parent, const char* name)
{
	if (parent < 0)
		return -1;
	int32 parentID = table->mounts[parent].id;
	for (int32 i = table->count - 1; i >= 0; i--) {
		const ns_mount& mount = table->mounts[i];
		if (mount.parent_id == parentID && mount.point == NULL
			&& mount.point_name[0] != '\0'
			&& strcmp(mount.point_name, name) == 0) {
			return i;
		}
	}
	return -1;
}


/*!	The host path of \a vnode's directory, for mountinfo's root field: the
	path inside its volume (the volume's mount point cut off).
*/
static char*
fs_root_of(struct vnode* vnode, bool isDirectory, const char* leaf)
{
	char* path = (char*)malloc(B_PATH_NAME_LENGTH);
	if (path == NULL)
		return NULL;
	dev_t device;
	ino_t node;
	node_ref_of(vnode, &device, &node);
	if (!isDirectory || vfs_entry_ref_to_path(device, node, NULL, true, path,
			B_PATH_NAME_LENGTH) != B_OK) {
		snprintf(path, B_PATH_NAME_LENGTH, "/%s", leaf != NULL ? leaf : "");
		return path;
	}
	dev_t pointDevice;
	ino_t pointNode;
	char* point = (char*)malloc(B_PATH_NAME_LENGTH);
	if (point != NULL
		&& vfs_get_mount_point(device, &pointDevice, &pointNode) == B_OK
		&& vfs_entry_ref_to_path(pointDevice, pointNode, NULL, true, point,
			B_PATH_NAME_LENGTH) == B_OK) {
		size_t length = strlen(point);
		if (strcmp(point, "/") != 0 && strncmp(path, point, length) == 0
			&& (path[length] == '/' || path[length] == '\0')) {
			memmove(path, path + length, strlen(path + length) + 1);
			if (path[0] == '\0')
				strcpy(path, "/");
		}
	}
	free(point);
	return path;
}


// #pragma mark - namespaces


static status_t
account_ns(renguin_mntns* ns)
{
	MutexLocker locker(sCountLock);
	if (sNamespaceCount >= kMaxNamespaces)
		return ENOSPC;
	sNamespaceCount++;
	uint32 inode;
	bool inUse;
	do {
		inode = sNextInode;
		if (sNextInode == kInitInode - 1) {
			sNextInode = kFirstInode;
			sInodesWrapped = true;
		} else
			sNextInode++;
		inUse = false;
		if (sInodesWrapped) {
			for (renguin_mntns* live = sLiveList; live != NULL;
					live = live->live_next) {
				if (live->inode == inode) {
					inUse = true;
					break;
				}
			}
		}
	} while (inUse);
	ns->inode = inode;
	ns->live_previous = NULL;
	ns->live_next = sLiveList;
	if (sLiveList != NULL)
		sLiveList->live_previous = ns;
	sLiveList = ns;
	return B_OK;
}


/*!	Security review of R3a: the mount namespaces and mounts each user
	namespace holds, charged to it and to every user namespace above it
	(Linux's inc_ucount() walks up the same way), and the mounts of all
	tables. Under sCountLock.
*/
struct owner_charge {
	owner_charge*	next;
	renguin_userns*	owner;
	int32			namespaces;
	int32			mounts;
};

static owner_charge* sCharges = NULL;
static int32 sMountCount = 0;


static owner_charge*
charge_of(renguin_userns* owner, bool create)
{
	for (owner_charge* entry = sCharges; entry != NULL; entry = entry->next) {
		if (entry->owner == owner)
			return entry;
	}
	if (!create)
		return NULL;
	owner_charge* entry = (owner_charge*)calloc(1, sizeof(owner_charge));
	if (entry == NULL)
		return NULL;
	entry->owner = owner;
	entry->next = sCharges;
	sCharges = entry;
	return entry;
}


static void
charge_drop_empty()
{
	for (owner_charge** link = &sCharges; *link != NULL;) {
		owner_charge* entry = *link;
		if (entry->namespaces == 0 && entry->mounts == 0) {
			*link = entry->next;
			free(entry);
		} else
			link = &entry->next;
	}
}


/*!	Charges \a namespaces and \a mounts (either may be negative) to
	\a owner and the user namespaces above it. ENOSPC when an increase is
	beyond a limit; nothing is charged then.
*/
static status_t
charge(renguin_userns* owner, int32 namespaces, int32 mounts)
{
	if (namespaces == 0 && mounts == 0)
		return B_OK;
	MutexLocker locker(sCountLock);
	if (mounts > 0 && sMountCount + mounts > kMaxMountsTotal)
		return ENOSPC;
	for (renguin_userns* level = owner; level != NULL;
			level = renguin_userns_parent(level)) {
		owner_charge* entry = charge_of(level, false);
		int32 haveNamespaces = entry != NULL ? entry->namespaces : 0;
		int32 haveMounts = entry != NULL ? entry->mounts : 0;
		if ((namespaces > 0
				&& haveNamespaces + namespaces > kMaxNamespacesPerOwner)
			|| (mounts > 0 && haveMounts + mounts > kMaxMountsPerOwner)) {
			return ENOSPC;
		}
	}
	// make the entries first, so that a failure changes nothing
	for (renguin_userns* level = owner; level != NULL;
			level = renguin_userns_parent(level)) {
		if (charge_of(level, namespaces > 0 || mounts > 0) == NULL
			&& (namespaces > 0 || mounts > 0)) {
			charge_drop_empty();
			return B_NO_MEMORY;
		}
	}
	for (renguin_userns* level = owner; level != NULL;
			level = renguin_userns_parent(level)) {
		owner_charge* entry = charge_of(level, false);
		if (entry == NULL)
			continue;
		entry->namespaces += namespaces;
		entry->mounts += mounts;
	}
	sMountCount += mounts;
	charge_drop_empty();
	return B_OK;
}


static void
unaccount_ns(renguin_mntns* ns)
{
	MutexLocker locker(sCountLock);
	sNamespaceCount--;
	if (ns->live_previous != NULL)
		ns->live_previous->live_next = ns->live_next;
	else
		sLiveList = ns->live_next;
	if (ns->live_next != NULL)
		ns->live_next->live_previous = ns->live_previous;
}


static renguin_mntns*
mntns_acquire(renguin_mntns* ns)
{
	if (ns != NULL)
		atomic_add(&ns->refs, 1);
	return ns;
}


renguin_mntns*
renguin_mntns_acquire(renguin_mntns* ns)
{
	return mntns_acquire(ns);
}


void
renguin_mntns_put(renguin_mntns* ns)
{
	if (ns == NULL || atomic_add(&ns->refs, -1) != 1)
		return;
	unaccount_ns(ns);
	charge(ns->owner, -1, -ns->charged_mounts);
	table_put(ns->table);
	renguin_userns_put(ns->owner);
	mutex_destroy(&ns->lock);
	mutex_destroy(&ns->pivot_lock);
	free(ns);
}


//! A new namespace owned by \a owner (taking a reference) with \a table
//! (taking it over).
static status_t
mntns_new(renguin_userns* owner, ns_table* table, renguin_mntns** _ns)
{
	renguin_mntns* ns = (renguin_mntns*)calloc(1, sizeof(renguin_mntns));
	if (ns == NULL)
		return B_NO_MEMORY;
	if (charge(owner, 1, table->count) != B_OK) {
		free(ns);
		return ENOSPC;
	}
	if (account_ns(ns) != B_OK) {
		charge(owner, -1, -table->count);
		free(ns);
		return ENOSPC;
	}
	ns->charged_mounts = table->count;
	ns->refs = 1;
	ns->owner = renguin_userns_acquire(owner);
	mutex_init(&ns->lock, "renguin mount namespace");
	mutex_init(&ns->pivot_lock, "renguin mount namespace pivot");
	ns->table = table;
	ns->generation = atomic_add(&sNextGeneration, 1);
	*_ns = ns;
	return B_OK;
}


uint32
renguin_mntns_inode(const renguin_mntns* ns)
{
	return ns != NULL ? ns->inode : kInitInode;
}


renguin_userns*
renguin_mntns_owner(const renguin_mntns* ns)
{
	return ns != NULL ? ns->owner : NULL;
}


// #pragma mark - membership


/*!	Which namespace each team in a later table is in, as userns.cpp keeps
	it: keyed by team ID, so it survives a Linux team's exec; the list
	holds the reference.
*/
struct mntns_member {
	mntns_member*	next;
	team_id			team;
	renguin_mntns*	ns;
	dev_t			cwd_device;		// security review of R3a: the working
	ino_t			cwd_node;		// directory chdir() entered, and the
	uint32			cwd_flags;		// flags of the mount it went through
									// (cwd_node -1: none recorded). Kept
									// across exec, copied on fork
	struct vnode*	root_vnode;		// R3b: the team's root, chroot()'s or
	int32			root_mount;		// pivot_root()'s (a reference; NULL:
									// the namespace's root), and the ID
									// of the mount it is the position in
};

static mutex sMembersLock = MUTEX_INITIALIZER("renguin mountns members");
static mntns_member* sMembers = NULL;


renguin_mntns*
renguin_mntns_member(team_id team)
{
	MutexLocker locker(sMembersLock);
	for (mntns_member* member = sMembers; member != NULL;
			member = member->next) {
		if (member->team == team)
			return member->ns;
	}
	return NULL;
}


renguin_mntns*
renguin_mntns_acquire_of(team_id team)
{
	MutexLocker locker(sMembersLock);
	for (mntns_member* member = sMembers; member != NULL;
			member = member->next) {
		if (member->team == team)
			return mntns_acquire(member->ns);
	}
	return NULL;
}


static mntns_member*
member_locked(team_id team)
{
	for (mntns_member* member = sMembers; member != NULL;
			member = member->next) {
		if (member->team == team)
			return member;
	}
	return NULL;
}


/*!	\a team's membership becomes \a ns (NULL: none). The working
	directory's record is kept from \a team's old entry, or, for a new
	one, copied from \a cwdFrom's (fork: the parent's).
*/
static status_t
set_member(team_id team, renguin_mntns* ns, team_id cwdFrom = -1,
	bool keepRoot = false)
{
	mntns_member* fresh = NULL;
	if (ns != NULL) {
		fresh = (mntns_member*)malloc(sizeof(mntns_member));
		if (fresh == NULL)
			return B_NO_MEMORY;
		fresh->team = team;
		fresh->ns = mntns_acquire(ns);
		fresh->cwd_device = -1;
		fresh->cwd_node = -1;
		fresh->cwd_flags = 0;
		fresh->root_vnode = NULL;
		fresh->root_mount = -1;
	}
	mntns_member* old = NULL;
	{
		MutexLocker locker(sMembersLock);
		for (mntns_member** link = &sMembers; *link != NULL;
				link = &(*link)->next) {
			if ((*link)->team == team) {
				old = *link;
				*link = old->next;
				break;
			}
		}
		mntns_member* from = old != NULL ? old
			: cwdFrom >= 0 ? member_locked(cwdFrom) : NULL;
		if (fresh != NULL && from != NULL) {
			fresh->cwd_device = from->cwd_device;
			fresh->cwd_node = from->cwd_node;
			fresh->cwd_flags = from->cwd_flags;
			// the root position: kept by exec (old), copied by fork (from);
			// a new namespace (unshare(), setns()) starts at its root
			// unless the caller asks to keep it (keepRoot)
			if (from->ns == ns || keepRoot) {
				fresh->root_vnode = from->root_vnode;
				fresh->root_mount = from->root_mount;
				if (fresh->root_vnode != NULL)
					vfs_acquire_vnode(fresh->root_vnode);
			}
		}
		if (fresh != NULL) {
			fresh->next = sMembers;
			sMembers = fresh;
		}
	}
	if (old != NULL) {
		if (old->root_vnode != NULL)
			vfs_put_vnode(old->root_vnode);
		renguin_mntns_put(old->ns);
		free(old);
	}
	return B_OK;
}


/*!	R3b: the calling team's root position (chroot(), pivot_root()), with a
	reference; false when it is the namespace's root.
*/
static bool
team_root(struct vnode** _vnode, int32* _mountID)
{
	team_id team = thread_get_current_thread()->team->id;
	MutexLocker locker(sMembersLock);
	mntns_member* member = member_locked(team);
	if (member == NULL || member->root_vnode == NULL)
		return false;
	*_vnode = member->root_vnode;
	vfs_acquire_vnode(*_vnode);
	*_mountID = member->root_mount;
	return true;
}


//! R3b: sets the calling team's root position (\a vnode NULL: the root).
static void
set_team_root(struct vnode* vnode, int32 mountID)
{
	team_id team = thread_get_current_thread()->team->id;
	struct vnode* old = NULL;
	{
		MutexLocker locker(sMembersLock);
		mntns_member* member = member_locked(team);
		if (member == NULL)
			return;
		old = member->root_vnode;
		member->root_vnode = vnode;
		member->root_mount = mountID;
		if (vnode != NULL)
			vfs_acquire_vnode(vnode);
	}
	if (old != NULL)
		vfs_put_vnode(old);
}


//! R3b review: what members_pivoted() needs, allocated before pivot_root()
//! changes anything, so that a lack of memory fails it (ENOMEM) unchanged
struct pivot_members {
	team_id*		teams;
	struct vnode**	released;
	int32			capacity;
};


static status_t
pivot_members_init(renguin_mntns* ns, pivot_members& members)
{
	team_id self = thread_get_current_thread()->team->id;
	int32 count = 0;
	{
		MutexLocker locker(sMembersLock);
		for (mntns_member* member = sMembers; member != NULL;
				member = member->next) {
			if (member->ns == ns && member->team != self)
				count++;
		}
	}
	// a few more for teams forked meanwhile (fork() does not wait for the
	// pivot; see members_pivoted())
	members.capacity = count + 16;
	members.teams = (team_id*)malloc(members.capacity * sizeof(team_id));
	members.released = (struct vnode**)malloc(
		members.capacity * sizeof(struct vnode*));
	if (members.teams == NULL || members.released == NULL) {
		free(members.teams);
		free(members.released);
		members.teams = NULL;
		members.released = NULL;
		return B_NO_MEMORY;
	}
	return B_OK;
}


/*!	R3b (security review): pivot_root()'s chroot_fs_refs() for the other
	teams of \a ns: a root position that was the old root (\a oldRoot in
	the mount \a oldMountID) becomes the new root (NULL when the new root
	is the namespace's own, \a newRoot in \a newMountID otherwise), and a
	working directory or I/O context root that was the old root's vnode
	becomes \a newRoot, recorded with \a newFlags. Otherwise such a team
	would keep the old root, detached by bubblewrap right after the pivot,
	with the flags it was entered with. The calling team does its own.
	Called with the namespace's pivot_lock held, so two pivots cannot
	interleave here; \a members (pivot_members_init()) is freed.
	A team that a member forks while this runs, after the list was read,
	may copy the old working directory (or root) from its parent before
	the parent's is moved: Linux's chroot_fs_refs() has the same window (a
	child in copy_process() is not yet on the task list it walks). More
	members than \a members has room for are such late children too.
*/
static void
members_pivoted(renguin_mntns* ns, pivot_members& members,
	struct vnode* oldRoot, int32 oldMountID, bool toNamespaceRoot,
	struct vnode* newRoot, int32 newMountID, uint32 newFlags)
{
	team_id self = thread_get_current_thread()->team->id;
	team_id* teams = members.teams;
	struct vnode** released = members.released;
	int32 count = 0;
	int32 releasedCount = 0;
	{
		MutexLocker locker(sMembersLock);
		for (mntns_member* member = sMembers; member != NULL
				&& count < members.capacity; member = member->next) {
			if (member->ns != ns || member->team == self)
				continue;
			teams[count++] = member->team;
			if (member->root_vnode != NULL
				&& member->root_mount == oldMountID
				&& same_node(member->root_vnode, oldRoot)) {
				released[releasedCount++] = member->root_vnode;
				member->root_vnode = toNamespaceRoot ? NULL : newRoot;
				member->root_mount = toNamespaceRoot ? -1 : newMountID;
				if (member->root_vnode != NULL)
					vfs_acquire_vnode(member->root_vnode);
			}
		}
	}
	for (int32 i = 0; i < releasedCount; i++)
		vfs_put_vnode(released[i]);
	free(released);

	dev_t oldDevice, newDevice;
	ino_t oldNode, newNode;
	node_ref_of(oldRoot, &oldDevice, &oldNode);
	node_ref_of(newRoot, &newDevice, &newNode);
	for (int32 i = 0; i < count; i++) {
		bool cwdMoved;
		if (vfs_replace_team_dirs(teams[i], oldRoot, newRoot, &cwdMoved)
				!= B_OK || !cwdMoved) {
			continue;
		}
		// the record goes with it, unless the team has chdir()ed since
		MutexLocker locker(sMembersLock);
		mntns_member* member = member_locked(teams[i]);
		if (member != NULL && member->cwd_device == oldDevice
			&& member->cwd_node == oldNode) {
			member->cwd_device = newDevice;
			member->cwd_node = newNode;
			member->cwd_flags = newFlags;
		}
	}
	free(teams);
	members.teams = NULL;
	members.released = NULL;
}


status_t
renguin_mntns_forked(team_id child, renguin_mntns* ns)
{
	// called by the forking team: the child's working directory is its
	// the root position goes with it, also into a clone(CLONE_NEWNS)'s copy
	return set_member(child, ns, thread_get_current_thread()->team->id,
		true);
}


/*!	The calling team's working directory, with a reference, and the flags
	of the mount it was entered through when chdir() recorded them (0
	otherwise). Read under the team's lock that renguin_ns_set_cwd()
	changes both under, so the two belong together.
*/
status_t
renguin_ns_cwd_vnode(struct vnode** _vnode, uint32* _mountFlags)
{
	*_mountFlags = 0;
	renguin_team* data = renguin_current_team();
	team_id team = thread_get_current_thread()->team->id;
	dev_t device;
	ino_t node;
	status_t status;
	{
		MutexLocker locker(data != NULL ? &data->lock : NULL);
		status = vfs_get_cwd(&device, &node);
		if (status != B_OK)
			return status;
		MutexLocker membersLocker(sMembersLock);
		mntns_member* member = member_locked(team);
		if (member != NULL && member->cwd_device == device
			&& member->cwd_node == node) {
			*_mountFlags = member->cwd_flags;
		}
	}
	return vfs_get_vnode(device, node, true, _vnode);
}


status_t
renguin_ns_set_cwd(int fd, uint32 mountFlags, bool kernel)
{
	renguin_team* data = renguin_current_team();
	team_id team = thread_get_current_thread()->team->id;
	MutexLocker locker(data != NULL ? &data->lock : NULL);
	status_t status = kernel ? vfs_setcwd_kernel_fd(fd)
		: _user_setcwd(fd, NULL);
	if (status != B_OK)
		return status;
	dev_t device;
	ino_t node;
	if (vfs_get_cwd(&device, &node) != B_OK) {
		device = -1;
		node = -1;
	}
	MutexLocker membersLocker(sMembersLock);
	mntns_member* member = member_locked(team);
	if (member != NULL) {
		member->cwd_device = device;
		member->cwd_node = node;
		member->cwd_flags = mountFlags;
	}
	return B_OK;
}


void
renguin_mntns_team_gone(team_id team)
{
	set_member(team, NULL);
}


void
renguin_mntns_init()
{
}


static renguin_mntns*
current_ns()
{
	renguin_team* data = renguin_current_team();
	return data != NULL ? data->mntns : NULL;
}


bool
renguin_ns_active()
{
	return current_ns() != NULL;
}


// #pragma mark - the first table's view


/*!	The first table as a table: the root (the Linux root, a chroot() root,
	or Haiku's "/" without a Linux root), with /boot, /dev and /proc named
	in it, which is what the first table shows of Haiku's tree (path.cpp
	falls through to Haiku's /boot, takes every /dev path from devfs, and
	/proc from procfs.cpp). A copy of it is a new namespace's table; it is
	also the view openat2() walks in the first table.
*/
static status_t
first_table(ns_table** _table)
{
	renguin_team* data = renguin_current_team();
	char* root = (char*)malloc(B_PATH_NAME_LENGTH);
	if (root == NULL)
		return B_NO_MEMORY;
	MemoryDeleter rootDeleter(root);
	bool haveRoot = data != NULL && data->have_linux_root;
	if (data != NULL) {
		MutexLocker locker(data->lock);
		strlcpy(root, data->root[0] != '\0' ? data->root : RENGUIN_LINUX_ROOT,
			B_PATH_NAME_LENGTH);
	} else
		strlcpy(root, RENGUIN_LINUX_ROOT, B_PATH_NAME_LENGTH);
	if (!haveRoot)
		strcpy(root, "/");

	// one mount per entry below (R5: five, with /sys; the table's size is
	// fixed when it is made)
	ns_table* table = table_new(5);
	if (table == NULL)
		return B_NO_MEMORY;

	struct entry {
		const char*	host;
		const char*	name;
		uint8		type;
		uint32		flags;
	} entries[] = {
		{ root, NULL, MOUNT_BIND, MNT_RELATIME },
		{ "/boot", "boot", MOUNT_BIND, MNT_RELATIME },
		{ "/dev", "dev", MOUNT_DEV, RENGUIN_MNT_NOSUID | MNT_RELATIME },
		{ NULL, "proc", MOUNT_PROC, RENGUIN_MNT_NOSUID | RENGUIN_MNT_NODEV
			| RENGUIN_MNT_NOEXEC | MNT_RELATIME },
		// R5: Renguin's /sys (sysfs.cpp), so that a namespace sees it, and
		// binds of its directories (Flatpak's /sys/block, /sys/bus, ...)
		// work, as they do of /proc's
		{ NULL, "sys", MOUNT_PROC, RENGUIN_MNT_NOSUID | RENGUIN_MNT_NODEV
			| RENGUIN_MNT_NOEXEC | MNT_RELATIME }
	};
	STATIC_ASSERT(B_COUNT_OF(entries) == 5);
	int32 rootID = -1;
	for (size_t i = 0; i < B_COUNT_OF(entries); i++) {
		if (!haveRoot && (i == 1 || i == 2))
			continue;		// Haiku's own /boot and /dev, already in "/"
		ns_mount& mount = table->mounts[table->count];
		memset(&mount, 0, sizeof(mount));
		mount.id = new_mount_id();
		mount.parent_id = rootID;
		mount.type = entries[i].type;
		mount.flags = entries[i].flags;
		if (entries[i].host != NULL) {
			status_t status = vfs_get_vnode_from_path(entries[i].host, true,
				&mount.root);
			if (status != B_OK) {
				if (i == 0) {
					table_put(table);
					return status;
				}
				continue;
			}
			struct stat st;
			node_stat(mount.root, &st);
			mount.root_device = st.st_dev;
			mount.root_node = st.st_ino;
			mount.root_is_dir = S_ISDIR(st.st_mode);
			mount.fs_root = fs_root_of(mount.root, true, NULL);
		} else {
			mount.fs_root = strdup("/");
			mount.sysfs = strcmp(entries[i].name, "sys") == 0;
		}
		if (entries[i].name != NULL) {
			strlcpy(mount.point_name, entries[i].name,
				sizeof(mount.point_name));
			char path[B_FILE_NAME_LENGTH + 2];
			snprintf(path, sizeof(path), "/%s", entries[i].name);
			mount.path = strdup(path);
		} else
			mount.path = strdup("/");
		table->count++;
		if (mount.path == NULL || mount.fs_root == NULL) {
			table_put(table);
			return B_NO_MEMORY;
		}
		if (i == 0)
			rootID = mount.id;
	}
	*_table = table;
	return B_OK;
}


/*!	Linux's lock_mnt_tree(): the mounts of a table copied into a namespace
	owned by a less privileged user namespace than the one it came from
	can no longer be unmounted on their own or moved (MNT_LOCKED), and the
	flags they have can no longer be cleared (MNT_LOCK_*).
*/
static void
lock_table(ns_table* table)
{
	for (int32 i = 0; i < table->count; i++) {
		uint32 flags = table->mounts[i].flags | MNT_LOCK_ATIME | MNT_LOCKED;
		if ((flags & RENGUIN_MNT_RDONLY) != 0)
			flags |= MNT_LOCK_RDONLY;
		if ((flags & RENGUIN_MNT_NODEV) != 0)
			flags |= MNT_LOCK_NODEV;
		if ((flags & RENGUIN_MNT_NOSUID) != 0)
			flags |= MNT_LOCK_NOSUID;
		if ((flags & RENGUIN_MNT_NOEXEC) != 0)
			flags |= MNT_LOCK_NOEXEC;
		table->mounts[i].flags = flags;
	}
}


/*!	copy_mnt_ns(): a new namespace owned by \a owner with a copy of the
	calling team's table (the first table's view when it has none).
	Mounts get new IDs, as in Linux; a copy into a namespace owned by
	another user namespace is locked.
*/
static status_t
copy_namespace(renguin_userns* owner, renguin_mntns** _ns)
{
	renguin_mntns* current = current_ns();
	ns_table* table;
	renguin_userns* sourceOwner;
	if (current != NULL) {
		ns_table* source = get_table(current);
		table = table_copy(source, 0);
		table_put(source);
		if (table == NULL)
			return B_NO_MEMORY;
		// new IDs, with the parents renumbered
		int32* ids = (int32*)malloc(sizeof(int32) * (table->count + 1));
		if (ids == NULL) {
			table_put(table);
			return B_NO_MEMORY;
		}
		for (int32 i = 0; i < table->count; i++)
			ids[i] = new_mount_id();
		for (int32 i = 0; i < table->count; i++) {
			int32 parent = index_of(table, table->mounts[i].parent_id);
			table->mounts[i].parent_id = parent >= 0 ? ids[parent] : -1;
		}
		for (int32 i = 0; i < table->count; i++)
			table->mounts[i].id = ids[i];
		free(ids);
		sourceOwner = current->owner;
	} else {
		status_t status = first_table(&table);
		if (status != B_OK)
			return status;
		sourceOwner = NULL;
	}
	if (owner != sourceOwner)
		lock_table(table);

	status_t status = mntns_new(owner, table, _ns);
	if (status != B_OK)
		table_put(table);
	return status;
}


// #pragma mark - the walk


struct walk_pos {
	int32			mount;		// index in the table; -1: under no mount
	struct vnode*	vnode;		// NULL in a /proc mount
	uint32			extra;		// RENGUIN_MNT_* of the descriptor (or
								// working directory) the walk started at,
								// while it stays in that mount: the mount
								// the descriptor was opened through, which
								// the table cannot tell apart from another
								// showing the same directory (Linux keeps
								// f_path.mnt). Cleared on entering another
								// mount
};

struct walk_context {
	ns_table*		table;
	walk_pos		root;		// the namespace's root (Linux's fs->root)
	walk_pos		start;		// where a relative walk began (openat2)
	struct vnode*	anchor;		// for mount -1: where ".." stops
	const char*		start_proc;	// a /proc start's directory, or ""
	const char*		proc_point;	// R3b: walk_dotdot() reached a mount point
								// on a /proc path (B_PROC_POINT)
	uint32			flags;
	int				links;
	bool			confined;	// a namespace's table (not the first's view)
	char*			fd_path;	// walk_buffers::fd_path (set by walk())
};

// R3b: walk_dotdot() stopped at a mount point on a /proc path (in
// context.proc_point); the walk goes on in /proc from there
#define B_PROC_POINT	(B_ERRORS_END + 0x5250)


static dev_t sDevfsDevice = -1;


/*!	R3b: the flags of a vnode under no mount of the table whose mount is not
	known (a descriptor or working directory from the first table, opened
	before unshare()): the first table's, where only /dev is nosuid
	(first_table()). Section 4.3: descriptors opened before unshare() or
	pivot_root() stay usable, as on Linux.
*/
static uint32
first_table_flags(struct vnode* vnode)
{
	if (vnode == NULL)
		return 0;
	if (sDevfsDevice < 0) {
		struct stat st;
		if (vfs_read_stat(-1, "/dev", true, &st, true) == B_OK)
			sDevfsDevice = st.st_dev;
	}
	dev_t device;
	ino_t node;
	vfs_vnode_to_node_ref(vnode, &device, &node);
	return device == sDevfsDevice ? RENGUIN_MNT_NOSUID : 0;
}


static void
pos_put(walk_pos& pos)
{
	if (pos.vnode != NULL)
		vfs_put_vnode(pos.vnode);
	pos.vnode = NULL;
}


static walk_pos
pos_copy(const walk_pos& pos)
{
	if (pos.vnode != NULL)
		vfs_acquire_vnode(pos.vnode);
	return pos;
}


static bool
same_pos(const walk_pos& a, const walk_pos& b)
{
	return a.mount == b.mount && same_node(a.vnode, b.vnode);
}


static uint32
public_flags(uint32 flags)
{
	return flags & (RENGUIN_MNT_RDONLY | RENGUIN_MNT_NOSUID
		| RENGUIN_MNT_NODEV | RENGUIN_MNT_NOEXEC);
}


//! R3b: the flags a mount gives its files (devpts and mqueue: no names
//! can be made or changed, RENGUIN_MNT_NOCREATE)
static uint32
mount_file_flags(const ns_mount& mount)
{
	uint32 flags = public_flags(mount.flags);
	int32 kind = mount_kind(mount);
	if (kind == RENGUIN_FS_DEVPTS || kind == RENGUIN_FS_MQUEUE)
		flags |= RENGUIN_MNT_RDONLY | RENGUIN_MNT_NOCREATE;
	return flags;
}


/*!	The mount flags a position has: its mount's, with those of the
	descriptor the walk started at while it is in that mount. Under no
	mount of a namespace's table: the descriptor's or working directory's
	own when it was opened through a namespace's walk (RENGUIN_MNT_KNOWN),
	the first table's otherwise (R3b, section 4.3: such a descriptor comes
	from the first table, where it is what it is on Linux too; before R3b
	this was read-only, nosuid, nodev and noexec).
*/
static uint32
pos_flags(const walk_context& context, const walk_pos& pos)
{
	uint32 flags = public_flags(pos.extra);
	if (pos.mount >= 0)
		flags |= mount_file_flags(context.table->mounts[pos.mount]);
	else if (context.confined && (pos.extra & RENGUIN_MNT_KNOWN) == 0)
		flags |= first_table_flags(pos.vnode);
	return flags;
}


/*!	Linux's follow_mount(): (\a pos) is moved onto the root of the newest
	mount on it, again and again. EXDEV with RESOLVE_NO_XDEV.
*/
static status_t
cross_mounts(walk_context& context, walk_pos& pos)
{
	if (pos.vnode == NULL || pos.mount < 0)
		return B_OK;
	for (int i = 0; i < 64; i++) {
		int32 covering = mount_on(context.table, pos.mount, pos.vnode);
		if (covering < 0)
			return B_OK;
		if ((context.flags & RENGUIN_NS_NO_XDEV) != 0)
			return EXDEV;
		const ns_mount& mount = context.table->mounts[covering];
		pos_put(pos);
		pos.mount = covering;
		pos.extra = 0;
		pos.vnode = mount.root;
		if (pos.vnode != NULL)
			vfs_acquire_vnode(pos.vnode);
	}
	return B_LINK_LIMIT;
}


//! Enters the mount \a index (its root) from wherever \a pos was.
static void
enter_mount(walk_context& context, walk_pos& pos, int32 index)
{
	pos_put(pos);
	pos.mount = index;
	pos.extra = 0;
	pos.vnode = context.table->mounts[index].root;
	if (pos.vnode != NULL)
		vfs_acquire_vnode(pos.vnode);
}


/*!	R3b: \a pos is at a mount's root (after entering it): for a /proc
	mount, its /proc path in \a procPath and onto any mounts on that path;
	for any other, onto the mounts on its root vnode (\a procPath empty).
*/
static status_t
enter_root(walk_context& context, walk_pos& pos, char* procPath, size_t size)
{
	for (int i = 0; i < 64; i++) {
		if (pos.vnode != NULL) {
			procPath[0] = '\0';
			status_t status = cross_mounts(context, pos);
			if (status != B_OK || pos.vnode != NULL)
				return status;
			continue;		// crossed onto a /proc mount
		}
		if (pos.mount < 0)
			return B_ENTRY_NOT_FOUND;
		proc_base(context.table->mounts[pos.mount], procPath, size);
		int32 on = proc_mount_on(context.table, pos.mount, procPath);
		if (on < 0)
			return B_OK;
		if ((context.flags & RENGUIN_NS_NO_XDEV) != 0)
			return EXDEV;
		enter_mount(context, pos, on);
	}
	return B_LINK_LIMIT;
}


/*!	R3b: in a /proc mount at \a procPath (a name was just added): onto the
	newest mount on that path, if any.
*/
static status_t
cross_proc(walk_context& context, walk_pos& pos, char* procPath, size_t size)
{
	int32 on = proc_mount_on(context.table, pos.mount, procPath);
	if (on < 0)
		return B_OK;
	if ((context.flags & RENGUIN_NS_NO_XDEV) != 0)
		return EXDEV;
	enter_mount(context, pos, on);
	return enter_root(context, pos, procPath, size);
}


/*!	"..": Linux's follow_dotdot() against the table. \a pos is the current
	directory (never in /proc: the caller handles that). B_PROC_POINT
	(R3b): it went up to a mount point on a /proc path, which
	context.proc_point names; \a pos is in that /proc mount.
*/
static status_t
walk_dotdot(walk_context& context, walk_pos& pos)
{
	const bool beneath = (context.flags
		& (RENGUIN_NS_BENEATH | RENGUIN_NS_IN_ROOT)) != 0;
	for (int i = 0; i < 64; i++) {
		// the walk's root: ".." stays (RESOLVE_BENEATH: leaving the start
		// is EXDEV)
		if (same_pos(pos, context.root))
			return B_OK;
		if (beneath && same_pos(pos, context.start)) {
			if ((context.flags & RENGUIN_NS_BENEATH) != 0)
				return EXDEV;
			return B_OK;
		}
		if (pos.mount < 0) {
			// under no mount: ".." stops at the anchor
			if (same_node(pos.vnode, context.anchor))
				return B_OK;
			break;
		}
		const ns_mount& mount = context.table->mounts[pos.mount];
		if (pos.vnode != NULL && !same_node(pos.vnode, mount.root))
			break;
		// at a mount's root: to its mount point, in the parent
		int32 parent = index_of(context.table, mount.parent_id);
		if (parent < 0)
			return B_OK;		// a root mount: stays
		if ((context.flags & RENGUIN_NS_NO_XDEV) != 0)
			return EXDEV;
		if (mount.point == NULL && mount.point_proc != NULL) {
			// R3b: a mount on a /proc path: the walk goes on in /proc
			pos_put(pos);
			pos.mount = parent;
			pos.extra = 0;
			pos.vnode = NULL;
			context.proc_point = mount.point_proc;
			return B_PROC_POINT;
		}
		if (mount.point == NULL) {
			// a name in the parent's root directory: ".." of it is that
			// directory
			enter_mount(context, pos, parent);
			return cross_mounts(context, pos);
		}
		pos_put(pos);
		pos.mount = parent;
		pos.extra = 0;
		pos.vnode = mount.point;
		vfs_acquire_vnode(pos.vnode);
	}

	if (pos.vnode == NULL)
		return B_ENTRY_NOT_FOUND;
	struct vnode* parent;
	status_t status = parent_of(pos.vnode, &parent);
	if (status != B_OK)
		return status;
	// path_connected(): the parent must still be inside the mount's root
	struct vnode* root = pos.mount >= 0
		? context.table->mounts[pos.mount].root : context.anchor;
	if (root == NULL || !is_below(parent, root)) {
		vfs_put_vnode(parent);
		return B_ENTRY_NOT_FOUND;
	}
	if ((context.flags & RENGUIN_NS_NO_XDEV) != 0) {
		dev_t a, b;
		ino_t x, y;
		node_ref_of(parent, &a, &x);
		node_ref_of(pos.vnode, &b, &y);
		if (a != b) {
			vfs_put_vnode(parent);
			return EXDEV;
		}
	}
	vfs_put_vnode(pos.vnode);
	pos.vnode = parent;
	return cross_mounts(context, pos);
}


/*!	Whether \a pos is the walk's start or below it, going up through the
	table as ".." does (without the walk's flags). Fails closed: false after
	kMaxUpward steps, or at the top.
*/
static bool
below_start(walk_context& context, const walk_pos& pos)
{
	walk_pos current = pos_copy(pos);
	bool below = false;
	for (int i = 0; i < kMaxUpward; i++) {
		if (same_pos(current, context.start)) {
			below = true;
			break;
		}
		if (same_pos(current, context.root) || current.vnode == NULL)
			break;
		if (current.mount < 0) {
			// under no mount: below the anchor, if the start is that
			below = context.start.mount < 0 && context.start.vnode != NULL
				&& is_below(current.vnode, context.start.vnode);
			break;
		}
		const ns_mount& mount = context.table->mounts[current.mount];
		if (same_node(current.vnode, mount.root)) {
			int32 parent = index_of(context.table, mount.parent_id);
			if (parent < 0)
				break;
			pos_put(current);
			current.mount = parent;
			current.vnode = mount.point != NULL ? mount.point
				: context.table->mounts[parent].root;
			if (current.vnode != NULL)
				vfs_acquire_vnode(current.vnode);
			continue;
		}
		struct vnode* up;
		if (parent_of(current.vnode, &up) != B_OK)
			break;
		if (same_node(up, current.vnode)) {
			vfs_put_vnode(up);
			break;
		}
		vfs_put_vnode(current.vnode);
		current.vnode = up;
	}
	pos_put(current);
	return below;
}


/*!	RESOLVE_BENEATH and RESOLVE_IN_ROOT after a "..": the walk must still be
	at or below where it started. It only goes up past the start when a
	directory on its way was moved out from under the start meanwhile;
	Linux notices that by the rename and mount sequence counts
	(handle_dots()) and fails with EAGAIN, so that the caller retries.
	Renguin checks the position itself, and fails the same way.
*/
static status_t
check_beneath(walk_context& context, const walk_pos& pos)
{
	if ((context.flags & (RENGUIN_NS_BENEATH | RENGUIN_NS_IN_ROOT)) == 0)
		return B_OK;
	return below_start(context, pos) ? B_OK : B_WOULD_BLOCK;
}


/*!	The mount \a vnode is in: the one whose root is its nearest ancestor
	(the newest of several on the same root). -1 when it is under none.
*/
static int32
containing_mount(const ns_table* table, struct vnode* vnode)
{
	vfs_acquire_vnode(vnode);
	struct vnode* current = vnode;
	int32 found = -1;
	for (int step = 0; step < kMaxUpward && found < 0; step++) {
		dev_t device;
		ino_t node;
		node_ref_of(current, &device, &node);
		for (int32 i = table->count - 1; i >= 0; i--) {
			const ns_mount& mount = table->mounts[i];
			if (mount.root != NULL && mount.root_device == device
				&& mount.root_node == node) {
				found = i;
				break;
			}
		}
		if (found >= 0)
			break;
		struct vnode* parent;
		if (parent_of(current, &parent) != B_OK)
			break;
		bool top = same_node(parent, current);
		vfs_put_vnode(current);
		current = parent;
		if (top)
			break;
	}
	vfs_put_vnode(current);
	return found;
}


/*!	The position of a starting vnode (descriptor, working directory): its
	mount from the team's cache when it is still valid for this table, with
	\a extra, the flags of the mount the descriptor was opened through.
	The cache's four fields are read and written together under the
	team's lock (security review of R3a: a thread could otherwise match
	one directory's node with another's mount). The generation is the one
	of \a context's table, read with it.
*/
static walk_pos
start_pos(walk_context& context, int32 generation, struct vnode* vnode,
	uint32 extra)
{
	walk_pos pos = { -1, vnode, extra };
	vfs_acquire_vnode(vnode);
	dev_t device;
	ino_t node;
	node_ref_of(vnode, &device, &node);
	renguin_team* data = renguin_current_team();
	if (data != NULL && generation >= 0) {
		MutexLocker locker(data->lock);
		if (data->start_generation == generation
			&& data->start_device == device && data->start_node == node) {
			pos.mount = index_of(context.table, data->start_mount);
		}
	}
	if (pos.mount < 0) {
		struct stat st;
		if (node_stat(vnode, &st) == B_OK && S_ISDIR(st.st_mode))
			pos.mount = containing_mount(context.table, vnode);
		if (pos.mount >= 0 && data != NULL && generation >= 0) {
			MutexLocker locker(data->lock);
			data->start_device = device;
			data->start_node = node;
			data->start_mount = context.table->mounts[pos.mount].id;
			data->start_generation = generation;
		}
	}
	return pos;
}


//! Linux's names under /dev, in Haiku's devfs (path.cpp's mapping)
static bool
dev_name(const char* name, bool inPts, char* host, size_t size,
	bool* _enterPts)
{
	*_enterPts = false;
	if (inPts) {
		// /dev/pts/<n> is /dev/tt/<l><h>
		uint32 index = 0;
		const char* p = name;
		if (*p < '0' || *p > '9')
			return false;
		for (; *p >= '0' && *p <= '9'; p++) {
			index = index * 10 + (*p - '0');
			if (index >= 16 * 26)
				return false;
		}
		if (*p != '\0')
			return false;
		snprintf(host, size, "%c%" B_PRIx32, (char)('p' + index / 16),
			index % 16);
		return true;
	}
	if (strcmp(name, "pts") == 0) {
		strlcpy(host, "tt", size);
		*_enterPts = true;
		return true;
	}
	return false;
}


struct walk_buffers {
	char	pending[B_PATH_NAME_LENGTH * 2];
	char	link[B_PATH_NAME_LENGTH];
	char	scratch[B_PATH_NAME_LENGTH * 2];
	char	proc[B_PATH_NAME_LENGTH];
	char	path[B_PATH_NAME_LENGTH];		// the namespace path so far
	char	fd_path[B_PATH_NAME_LENGTH];
		// PR #108 review, third round: the recorded namespace path of the
		// descriptor a /proc/self/fd/<n> link just followed led to, from
		// the same lookup as its object (proc_object()); "": none
};


static void
path_push(char* path, const char* name)
{
	size_t length = strlen(path);
	if (length + 1 + strlen(name) + 1 > B_PATH_NAME_LENGTH)
		return;
	if (length > 1 || path[0] != '/')
		strcat(path, "/");
	strcat(path, name);
}


static void
path_pop(char* path)
{
	char* slash = strrchr(path, '/');
	if (slash == NULL || slash == path)
		strcpy(path, "/");
	else
		*slash = '\0';
}


static status_t proc_object(ns_table* table, const char* procPath,
	struct vnode** _vnode, uint32* _flags, int32* _index, char* fdPath,
	size_t fdPathSize);
static int32 find_mount(const ns_table* table, int32 id);


/*!	R3b: \a procPath (just extended by a name) is the calling team's own
	/proc/<pid>/exe, cwd or root, followed in the middle of a path (or at
	its end with RENGUIN_NS_FOLLOW): the walk goes on at its object, by
	vnode, as Linux's nd_jump_link(); root is the walk's root position
	itself, so ".." stays there. B_BAD_TYPE: not such a link.
*/
static status_t
follow_proc_link(walk_context& context, walk_pos& pos, const char* procPath,
	bool isLast)
{
	size_t length = strlen(procPath);
	bool isRoot = length >= 5 && strcmp(procPath + length - 5, "/root") == 0;
	struct vnode* object;
	uint32 objectFlags;
	int32 index;
	status_t status = proc_object(context.table, procPath, &object,
		&objectFlags, &index, context.fd_path, B_PATH_NAME_LENGTH);
	if (status != B_OK)
		return status;
	if ((context.flags & RENGUIN_NS_NO_MAGICLINKS) != 0
		|| ++context.links > kMaxLinks) {
		vfs_put_vnode(object);
		return B_LINK_LIMIT;
	}
	// security review of R3b: Linux's nd_jump_link() refuses a scoped walk
	// (RESOLVE_BENEATH, RESOLVE_IN_ROOT) and, with RESOLVE_NO_XDEV, a jump
	// into another mount (the object is never in this /proc mount): EXDEV
	if ((context.flags & (RENGUIN_NS_BENEATH | RENGUIN_NS_IN_ROOT)) != 0
		|| ((context.flags & RENGUIN_NS_NO_XDEV) != 0 && index != pos.mount)) {
		vfs_put_vnode(object);
		return EXDEV;
	}
	struct stat st;
	if (!isLast && (node_stat(object, &st) != B_OK || !S_ISDIR(st.st_mode))) {
		vfs_put_vnode(object);
		return B_NOT_A_DIRECTORY;
	}
	pos_put(pos);
	if (isRoot && same_node(object, context.root.vnode)) {
		vfs_put_vnode(object);
		pos = pos_copy(context.root);
		return B_OK;
	}
	pos.mount = index;
	pos.vnode = object;
	pos.extra = objectFlags | RENGUIN_MNT_KNOWN;
	return B_OK;
}


/*!	The walk (rule 2.4). \a pos is where it starts (consumed); \a path the
	Linux path (absolute ones start at the context's root, or, with
	RENGUIN_NS_IN_ROOT, at the start). Fills \a result.
*/
static status_t
walk(walk_context& context, walk_pos pos, const char* path,
	renguin_ns_path* result, walk_buffers* buffers)
{
	const uint32 flags = context.flags;
	char* pending = buffers->pending;
	char* nsPath = buffers->path;
	context.fd_path = buffers->fd_path;
	buffers->fd_path[0] = '\0';
	char* procPath = buffers->proc;
		// the caller's: "" or a /proc directory the walk starts in
	bool inPts = false;
	bool trailingSlash = false;
	renguin_fs_instance* ptmxOf = NULL;
	renguin_fs_instance* ptyOf = NULL;	// step 2c: the last name was a
						// pty of this devpts instance
		// R3b: the walk ends at a devpts instance's ptmx

	if (strlcpy(pending, path, sizeof(buffers->pending))
			>= sizeof(buffers->pending)) {
		pos_put(pos);
		return B_NAME_TOO_LONG;
	}
	{
		size_t length = strlen(pending);
		trailingSlash = length > 0 && pending[length - 1] == '/';
	}

	// walk_dir: the last directory with an entry name (for "dir"/"name")
	walk_pos dir = { -1, NULL };
	result->name[0] = '\0';

	const char* p = pending;
	if (*p == '/') {
		if ((flags & RENGUIN_NS_BENEATH) != 0) {
			pos_put(pos);
			return EXDEV;
		}
		pos_put(pos);
		pos = pos_copy((flags & RENGUIN_NS_IN_ROOT) != 0
			? context.start : context.root);
		strcpy(nsPath, "/");
		if (pos.vnode == NULL && pos.mount >= 0
			&& context.table->mounts[pos.mount].type == MOUNT_PROC) {
			if ((flags & RENGUIN_NS_IN_ROOT) != 0
				&& context.start_proc[0] != '\0') {
				strlcpy(procPath, context.start_proc, sizeof(buffers->proc));
			} else {
				proc_base(context.table->mounts[pos.mount], procPath,
					sizeof(buffers->proc));
			}
		}
	}

	status_t status = B_OK;
	while (true) {
		while (*p == '/')
			p++;
		if (*p == '\0')
			break;
		const char* component = p;
		while (*p != '\0' && *p != '/')
			p++;
		size_t componentLength = p - component;
		const char* rest = p;
		while (*rest == '/')
			rest++;
		const bool isLast = *rest == '\0';
		if (componentLength >= B_FILE_NAME_LENGTH) {
			status = B_NAME_TOO_LONG;
			break;
		}
		char name[B_FILE_NAME_LENGTH];
		memcpy(name, component, componentLength);
		name[componentLength] = '\0';

		const bool dot = strcmp(name, ".") == 0;
		const bool dotdot = strcmp(name, "..") == 0;
		if (isLast && (flags & RENGUIN_NS_PARENT) != 0 && (dot || dotdot))
			result->leaf_special = true;

		// in a /proc mount: the path is procfs.cpp's, except for ".." at
		// its root, which leaves it
		if (pos.vnode == NULL && pos.mount >= 0) {
			if (dotdot && context.start_proc[0] != '\0'
				&& (flags & (RENGUIN_NS_BENEATH | RENGUIN_NS_IN_ROOT)) != 0
				&& pos.mount == context.start.mount
				&& strcmp(procPath, context.start_proc) == 0) {
				// ".." at a /proc start: RESOLVE_BENEATH leaves (EXDEV),
				// RESOLVE_IN_ROOT stays
				if ((flags & RENGUIN_NS_BENEATH) != 0) {
					status = EXDEV;
					break;
				}
				continue;
			}
			char base[RENGUIN_PROC_PATH_MAX];
			proc_base(context.table->mounts[pos.mount], base, sizeof(base));
			if (dotdot && strcmp(procPath, base) == 0) {
				const ns_mount& mount = context.table->mounts[pos.mount];
				int32 parent = index_of(context.table, mount.parent_id);
				if (parent < 0 || same_pos(pos, context.root)) {
					continue;
				}
				if (mount.point == NULL && mount.point_proc != NULL) {
					// R3b: mounted on a /proc path: ".." goes on from there
					if ((flags & RENGUIN_NS_NO_XDEV) != 0) {
						status = EXDEV;
						break;
					}
					strlcpy(procPath, mount.point_proc, sizeof(buffers->proc));
					pos.mount = parent;
					pos.extra = 0;
					p = component;
					continue;
				}
				if (mount.point == NULL)
					enter_mount(context, pos, parent);
				else {
					pos_put(pos);
					pos.mount = parent;
					pos.extra = 0;
					pos.vnode = mount.point;
					vfs_acquire_vnode(pos.vnode);
					status = walk_dotdot(context, pos);
					if (status == B_PROC_POINT) {
						strlcpy(procPath, context.proc_point,
							sizeof(buffers->proc));
						status = B_OK;
						p = component;
						continue;
					}
					if (status != B_OK)
						break;
				}
				status = check_beneath(context, pos);
				if (status != B_OK)
					break;
				if (pos.vnode == NULL) {
					proc_base(context.table->mounts[pos.mount], procPath,
						sizeof(buffers->proc));
				} else
					procPath[0] = '\0';
				path_pop(nsPath);
				continue;
			}
			if (dot)
				continue;
			if (dotdot) {
				path_pop(procPath);
				path_pop(nsPath);
				continue;
			}
			if (strlen(procPath) + 1 + componentLength + 1
					> RENGUIN_PROC_PATH_MAX) {
				status = B_NAME_TOO_LONG;
				break;
			}
			strcat(procPath, "/");
			strcat(procPath, name);
			path_push(nsPath, name);
			// R3b: a mount on this /proc path
			status = cross_proc(context, pos, procPath, sizeof(buffers->proc));
			if (status != B_OK)
				break;
			if (pos.vnode == NULL && context.confined
				&& (!isLast || (flags & RENGUIN_NS_FOLLOW) != 0)) {
				// R3b: through the team's own exe, cwd or root; R5: and
				// fd/<n>
				status = follow_proc_link(context, pos, procPath, isLast);
				if (status == B_BAD_TYPE) {
					status = B_OK;
					continue;
				}
				if (status != B_OK)
					break;
				procPath[0] = '\0';
				pos_put(dir);
				struct stat linkStat;
				if (pos.vnode != NULL && node_stat(pos.vnode, &linkStat) == B_OK
					&& !S_ISDIR(linkStat.st_mode)) {
					// R5: a file through fd/<n>: the path its O_PATH open()
					// resolved (a file has no ".." to name it by), and its
					// name, for a bind's root inside its volume
					// (PR #108 review, third round: from the lookup that
					// gave the object, follow_proc_link()'s)
					if (buffers->fd_path[0] != '\0')
						strlcpy(nsPath, buffers->fd_path, B_PATH_NAME_LENGTH);
					else
						strcpy(nsPath, "(unreachable)");
					const char* slash = strrchr(nsPath, '/');
					strlcpy(result->name, slash != NULL ? slash + 1 : nsPath,
						sizeof(result->name));
				} else if (pos.vnode != NULL && renguin_ns_vnode_path(pos.vnode,
						nsPath, B_PATH_NAME_LENGTH) != B_OK) {
					strcpy(nsPath, "/");
				}
			}
			continue;
		}

		if (dot) {
			if (pos.vnode == NULL) {
				status = B_ENTRY_NOT_FOUND;
				break;
			}
			struct stat st;
			status = node_stat(pos.vnode, &st);
			if (status == B_OK && !S_ISDIR(st.st_mode))
				status = B_NOT_A_DIRECTORY;
			if (status != B_OK)
				break;
			pos_put(dir);
			continue;
		}
		if (dotdot) {
			struct stat st;
			status = node_stat(pos.vnode, &st);
			if (status == B_OK && !S_ISDIR(st.st_mode))
				status = B_NOT_A_DIRECTORY;
			if (status == B_OK)
				status = walk_dotdot(context, pos);
			if (status == B_PROC_POINT) {
				// R3b: at a mount point on a /proc path: ".." from there
				strlcpy(procPath, context.proc_point, sizeof(buffers->proc));
				status = B_OK;
				pos_put(dir);
				p = component;
				continue;
			}
			if (status == B_OK)
				status = check_beneath(context, pos);
			if (status != B_OK)
				break;
			pos_put(dir);
			path_pop(nsPath);
			if (pos.vnode == NULL) {
				proc_base(context.table->mounts[pos.mount], procPath,
					sizeof(buffers->proc));
			}
			continue;
		}

		struct stat dirStat;
		status = node_stat(pos.vnode, &dirStat);
		if (status != B_OK)
			break;
		if (!S_ISDIR(dirStat.st_mode)) {
			status = B_NOT_A_DIRECTORY;
			break;
		}

		// a mount named in this mount's root directory (the first table's
		// /boot, /dev and /proc, which the root may lack)
		int32 named = -1;
		if (pos.mount >= 0
			&& same_node(pos.vnode, context.table->mounts[pos.mount].root)) {
			named = mount_named(context.table, pos.mount, name);
		}

		if (isLast && (flags & RENGUIN_NS_PARENT) != 0) {
			// the entry itself is not resolved: its directory and name
			pos_put(dir);
			dir = pos_copy(pos);
			strlcpy(result->name, name, sizeof(result->name));
			result->leaf_mounted = named >= 0;
			struct vnode* leaf = NULL;
			if (named < 0 && lookup_one(pos.vnode, name, &leaf) == B_OK) {
				// Linux's is_local_mountpoint(): a mount point of any
				// mount of the namespace, not only of this one (security
				// review of R3a)
				result->leaf_mounted = is_mount_point(context.table, leaf);
				result->vnode = leaf;
			}
			path_push(nsPath, name);
			break;
		}

		walk_pos next = { pos.mount, NULL, pos.extra };
		if (named >= 0) {
			if ((flags & RENGUIN_NS_NO_XDEV) != 0) {
				status = EXDEV;
				break;
			}
			next.mount = named;
			next.extra = 0;
			next.vnode = context.table->mounts[named].root;
			if (next.vnode != NULL)
				vfs_acquire_vnode(next.vnode);
			status = enter_root(context, next, procPath,
				sizeof(buffers->proc));
			if (status != B_OK) {
				pos_put(next);
				break;
			}
			pos_put(dir);
			pos_put(pos);
			pos = next;
			path_push(nsPath, name);
			inPts = false;
			ptmxOf = NULL;
			ptyOf = NULL;
			continue;
		}

		// Linux's names in Haiku's /dev
		const char* lookupName = name;
		char hostName[B_FILE_NAME_LENGTH];
		bool enterPts = false;
		if (pos.mount >= 0
			&& context.table->mounts[pos.mount].type == MOUNT_DEV) {
			bool atRoot = same_node(pos.vnode,
				context.table->mounts[pos.mount].root);
			if ((atRoot || inPts) && dev_name(name, inPts && !atRoot,
					hostName, sizeof(hostName), &enterPts)) {
				lookupName = hostName;
			} else if (atRoot && strcmp(name, "uinput") == 0) {
				// Linux has it in both places; Renga's is /dev/input/uinput
				struct vnode* input;
				status = lookup_one(pos.vnode, "input", &input);
				if (status != B_OK)
					break;
				vfs_put_vnode(pos.vnode);
				pos.vnode = input;
			}
		}

		// R3b: a devpts instance's directory names its own ptys and ptmx,
		// never the files it keeps for readdir
		bool isPtmx = false;
		renguin_fs_instance* devpts = NULL;
		if (pos.mount >= 0
			&& mount_kind(context.table->mounts[pos.mount])
				== RENGUIN_FS_DEVPTS
			&& same_node(pos.vnode, renguin_fs_instance_root(
				context.table->mounts[pos.mount].instance))) {
			devpts = context.table->mounts[pos.mount].instance;
			status = renguin_devpts_lookup(devpts, name, &next.vnode,
				&isPtmx);
		} else
			status = lookup_one(pos.vnode, lookupName, &next.vnode);
		if (status != B_OK) {
			if (status == B_ENTRY_NOT_FOUND && isLast
				&& (flags & RENGUIN_NS_CREATE) != 0) {
				pos_put(dir);
				dir = pos_copy(pos);
				strlcpy(result->name, lookupName, sizeof(result->name));
				path_push(nsPath, name);
				status = B_OK;
				pos_put(pos);
				pos.vnode = NULL;
				pos.mount = -2;		// missing
			}
			break;
		}
		if ((flags & RENGUIN_NS_NO_XDEV) != 0) {
			dev_t a, b;
			ino_t x, y;
			node_ref_of(next.vnode, &a, &x);
			node_ref_of(pos.vnode, &b, &y);
			if (a != b) {
				vfs_put_vnode(next.vnode);
				status = EXDEV;
				break;
			}
		}
		struct stat st;
		status = node_stat(next.vnode, &st);
		if (status != B_OK) {
			vfs_put_vnode(next.vnode);
			break;
		}

		if (S_ISLNK(st.st_mode) && (!isLast || trailingSlash
				|| (flags & RENGUIN_NS_FOLLOW) != 0)) {
			if ((flags & RENGUIN_NS_NO_SYMLINKS) != 0) {
				vfs_put_vnode(next.vnode);
				status = B_LINK_LIMIT;
				break;
			}
			if (++context.links > kMaxLinks) {
				vfs_put_vnode(next.vnode);
				status = B_LINK_LIMIT;
				break;
			}
			size_t linkLength = sizeof(buffers->link) - 1;
			status = vfs_read_symlink_vnode(next.vnode, buffers->link,
				&linkLength);
			vfs_put_vnode(next.vnode);
			if (status != B_OK)
				break;
			if (linkLength >= sizeof(buffers->link) - 1) {
				status = B_NAME_TOO_LONG;
				break;
			}
			buffers->link[linkLength] = '\0';
			if (linkLength == 0) {
				status = B_ENTRY_NOT_FOUND;
				break;
			}
			// pending = target + "/" + rest
			size_t restLength = strlen(rest);
			if (linkLength + 1 + restLength + 1 > sizeof(buffers->scratch)) {
				status = B_NAME_TOO_LONG;
				break;
			}
			memcpy(buffers->scratch, buffers->link, linkLength);
			if (restLength > 0) {
				buffers->scratch[linkLength] = '/';
				memcpy(buffers->scratch + linkLength + 1, rest,
					restLength + 1);
			} else if (trailingSlash) {
				buffers->scratch[linkLength] = '/';
				buffers->scratch[linkLength + 1] = '\0';
			} else
				buffers->scratch[linkLength] = '\0';
			strlcpy(pending, buffers->scratch, sizeof(buffers->pending));
			p = pending;
			if (buffers->link[0] == '/') {
				if ((flags & RENGUIN_NS_BENEATH) != 0) {
					status = EXDEV;
					break;
				}
				pos_put(pos);
				pos = pos_copy((flags & RENGUIN_NS_IN_ROOT) != 0
					? context.start : context.root);
				strcpy(nsPath, "/");
				procPath[0] = '\0';
				if (pos.vnode == NULL) {
					if ((flags & RENGUIN_NS_IN_ROOT) != 0
						&& context.start_proc[0] != '\0') {
						strlcpy(procPath, context.start_proc,
							sizeof(buffers->proc));
					} else {
						proc_base(context.table->mounts[pos.mount], procPath,
							sizeof(buffers->proc));
					}
				}
				inPts = false;
			}
			pos_put(dir);
			continue;
		}

		if ((!isLast || trailingSlash) && !S_ISDIR(st.st_mode)) {
			vfs_put_vnode(next.vnode);
			status = B_NOT_A_DIRECTORY;
			break;
		}

		pos_put(dir);
		dir = pos_copy(pos);
		strlcpy(result->name, lookupName, sizeof(result->name));
		pos_put(pos);
		pos = next;
		inPts = enterPts;
		ptmxOf = isPtmx ? devpts : NULL;
		ptyOf = isPtmx ? NULL : devpts;
		status = cross_mounts(context, pos);
		if (status != B_OK)
			break;
		if (pos.mount != next.mount || !same_node(pos.vnode, next.vnode)) {
			// a mount root: no entry name
			pos_put(dir);
			result->name[0] = '\0';
			inPts = false;
			ptmxOf = NULL;
			ptyOf = NULL;
		}
		path_push(nsPath, name);
		if (pos.vnode == NULL) {
			status = enter_root(context, pos, procPath,
				sizeof(buffers->proc));
			if (status != B_OK)
				break;
		}
	}

	if (status == B_OK && (flags & RENGUIN_NS_MOUNTPOINT) != 0
		&& pos.mount >= 0 && pos.vnode != NULL) {
		// R3b: umount2() and pivot_root()'s put_old take the newest mount
		// on the place they name, also on "." or a start (Linux's
		// LOOKUP_MOUNTPOINT, lock_mount())
		walk_pos before = pos_copy(pos);
		status = cross_mounts(context, pos);
		if (status == B_OK && !same_pos(before, pos)) {
			pos_put(dir);
			result->name[0] = '\0';
			ptmxOf = NULL;
			ptyOf = NULL;
			if (pos.vnode == NULL) {
				status = enter_root(context, pos, procPath,
					sizeof(buffers->proc));
			}
		}
		pos_put(before);
	}

	if (status == B_OK
		&& (flags & (RENGUIN_NS_BENEATH | RENGUIN_NS_IN_ROOT)) != 0) {
		// Linux's complete_walk(): a scoped walk's result must be below the
		// start (a directory moved meanwhile may have taken it out); a
		// file is checked by the directory it was found in
		const walk_pos* last = &pos;
		if (pos.mount == -2 || ((flags & RENGUIN_NS_PARENT) != 0
				&& dir.vnode != NULL)) {
			last = &dir;
		} else if (pos.vnode != NULL && dir.vnode != NULL) {
			struct stat st;
			if (node_stat(pos.vnode, &st) != B_OK || !S_ISDIR(st.st_mode))
				last = &dir;
		}
		if (last->vnode != NULL && !below_start(context, *last))
			status = EXDEV;
	}

	if (status != B_OK) {
		pos_put(pos);
		pos_put(dir);
		return status;
	}

	if (pos.mount == -2) {
		// a missing last component (RENGUIN_NS_CREATE)
		result->vnode = NULL;
	} else if ((flags & RENGUIN_NS_PARENT) != 0 && dir.vnode != NULL) {
		// result->vnode is the entry, if it exists; pos is its directory
		pos_put(pos);
	} else if (pos.vnode == NULL && pos.mount >= 0) {
		// in /proc
		if ((flags & RENGUIN_NS_NO_PROC) != 0) {
			pos_put(dir);
			return B_ENTRY_NOT_FOUND;
		}
		result->in_proc = true;
		strlcpy(result->proc_path, procPath[0] != '\0' ? procPath : "/proc",
			sizeof(result->proc_path));
		if (trailingSlash && strlen(result->proc_path) + 2
				<= sizeof(result->proc_path)) {
			strcat(result->proc_path, "/");
		}
		result->mount_id = context.table->mounts[pos.mount].id;
		result->flags = public_flags(context.table->mounts[pos.mount].flags);
		char base[RENGUIN_PROC_PATH_MAX];
		proc_base(context.table->mounts[pos.mount], base, sizeof(base));
		result->mount_root = strcmp(procPath, base) == 0;
		pos_put(dir);
		return B_OK;
	} else {
		if ((flags & RENGUIN_NS_PARENT) != 0) {
			// "/", "." or "..": no entry name
			result->leaf_special = true;
		}
		result->vnode = pos.vnode;
		result->mount_id = pos.mount >= 0
			? context.table->mounts[pos.mount].id : -1;
		result->flags = pos_flags(context, pos);
		result->mount_root = pos.mount >= 0 && same_node(pos.vnode,
			context.table->mounts[pos.mount].root);
		if (ptmxOf != NULL && (flags & RENGUIN_NS_PARENT) == 0)
			result->devpts = renguin_fs_instance_acquire(ptmxOf);
		if (ptyOf != NULL && (flags & RENGUIN_NS_PARENT) == 0)
			result->pty_of = renguin_fs_instance_acquire(ptyOf);
		pos.vnode = NULL;
	}

	if (dir.vnode != NULL) {
		result->dir = dir.vnode;
		result->dir_mount_id = dir.mount >= 0
			? context.table->mounts[dir.mount].id : -1;
		result->dir_flags = pos_flags(context, dir);
		if (result->vnode == NULL || (flags & RENGUIN_NS_PARENT) != 0) {
			result->mount_id = result->dir_mount_id;
			result->flags = result->dir_flags;
		}
		dir.vnode = NULL;
	} else
		result->name[0] = '\0';
	return B_OK;
}


// #pragma mark - lookups


static void
init_result(renguin_ns_path* result)
{
	memset(result, 0, sizeof(*result));
	result->mount_id = result->dir_mount_id = -1;
}


void
renguin_ns_path_put(renguin_ns_path* result)
{
	if (result->vnode != NULL)
		vfs_put_vnode(result->vnode);
	if (result->dir != NULL)
		vfs_put_vnode(result->dir);
	if (result->devpts != NULL)
		renguin_fs_instance_put(result->devpts);
	if (result->pty_of != NULL)
		renguin_fs_instance_put(result->pty_of);
	free(result->path);
	init_result(result);
}


/*!	The calling team's root as a position, with a reference: the root
	chroot() chose (R3b), or the namespace's root mount's. A chroot() root
	whose mount is gone (umount2(MNT_DETACH) of it) is under no mount: the
	walk stays below it, with the first table's flags (section 4.3). \a
	confined: false for the first table's view (openat2()), where the team
	root is the table's root.
*/
static status_t
root_pos(ns_table* table, walk_pos* _pos, bool confined)
{
	struct vnode* vnode;
	int32 mountID;
	if (confined && team_root(&vnode, &mountID)) {
		_pos->vnode = vnode;
		_pos->extra = 0;
		_pos->mount = index_of(table, mountID);
		if (_pos->mount < 0 || table->mounts[_pos->mount].root == NULL
			|| !is_below(vnode, table->mounts[_pos->mount].root)) {
			_pos->mount = containing_mount(table, vnode);
		}
		return B_OK;
	}
	int32 index = root_index(table);
	if (index < 0)
		return B_ENTRY_NOT_FOUND;
	_pos->mount = index;
	_pos->extra = 0;
	_pos->vnode = table->mounts[index].root;
	if (_pos->vnode != NULL)
		vfs_acquire_vnode(_pos->vnode);
	return B_OK;
}


/*!	The links of a /proc path the walk handed to procfs.cpp: "self",
	"thread-self" and "mounts" are plain links (RESOLVE_NO_SYMLINKS
	refuses them where they are followed), <pid>/exe, cwd, root, fd/<n>,
	ns/<kind> and map_files/<x> magic ones (RESOLVE_NO_MAGICLINKS too).
*/
static void
proc_links(const char* procPath, bool follow, bool* _plain, bool* _magic)
{
	*_plain = *_magic = false;
	size_t topLength;
	if (is_sys_path(procPath, &topLength))
		return;		// R5: /sys has no magic links
	const char* components[4] = { NULL, NULL, NULL, NULL };
	size_t lengths[4] = { 0, 0, 0, 0 };
	int count = 0;
	const char* p = procPath + 5;		// after "/proc"
	while (*p != '\0' && count < 4) {
		while (*p == '/')
			p++;
		if (*p == '\0')
			break;
		components[count] = p;
		while (*p != '\0' && *p != '/')
			p++;
		lengths[count] = p - components[count];
		count++;
	}
	while (*p == '/')
		p++;
	const bool more = *p != '\0';
	if (count == 0)
		return;
	#define IS(i, text) (lengths[i] == strlen(text) \
		&& memcmp(components[i], text, lengths[i]) == 0)
	if (IS(0, "self") || IS(0, "thread-self") || IS(0, "mounts")) {
		if (count > 1 || follow)
			*_plain = true;
	}
	if (count >= 2 && (IS(1, "exe") || IS(1, "cwd") || IS(1, "root"))) {
		if (count > 2 || more || follow)
			*_magic = true;
	}
	if (count >= 3 && (IS(1, "fd") || IS(1, "ns") || IS(1, "map_files"))) {
		if (count > 3 || more || follow)
			*_magic = true;
	}
	#undef IS
}


/*!	The object of /proc/<pid>/exe, cwd or root inside a namespace, by vnode
	(renguin_proc_link_vnode(), which checks the team), the flags of its
	mount, and the mount's index in \a table (-1: none found). A directory
	under no mount of the table gets UNDER_NO_MOUNT_FLAGS (fail closed).
*/
static status_t
proc_object(ns_table* table, const char* procPath, struct vnode** _vnode,
	uint32* _flags, int32* _index, char* fdPath, size_t fdPathSize)
{
	struct vnode* object;
	uint32 flags;
	bool exact;
	int32 recorded = -1;
	char recordedPath[B_PATH_NAME_LENGTH];
	recordedPath[0] = '\0';
	if (fdPath != NULL && fdPathSize > 0)
		fdPath[0] = '\0';
	// PR #108 review, third round: the object, its flags, and its record
	// (mount and path) from one lookup of the descriptor
	status_t status = renguin_proc_link_vnode(procPath, &object, &flags,
		&exact, &recorded, recordedPath, sizeof(recordedPath));
	if (status != B_OK)
		return status;
	int32 index = -1;
	struct stat st;
	if (node_stat(object, &st) == B_OK && S_ISDIR(st.st_mode))
		index = containing_mount(table, object);
	else if (status == B_OK) {
		// R5: a file through /proc/self/fd/<n> (bubblewrap's binds of
		// /dev/null and the like): a file has no ".." to find its mount
		// by; the mount its open() resolved through, kept with the open
		// file description (renguin_install_kernel_fd_marked()). Its flags come
		// from the descriptor (exact), and bind_mount() keeps, and locks,
		// any restrictive flag the source has beyond its mount's.
		if (recorded >= 0)
			index = find_mount(table, recorded);
		// PR #108 review, finding 3: no record (opened before the
		// namespace, or the mount is gone): no mount, and a bind through it
		// is EINVAL (Linux's check_mnt()); no guess
	}
	if (!exact) {
		flags |= index >= 0 ? public_flags(table->mounts[index].flags)
			: UNDER_NO_MOUNT_FLAGS;
	}
	if (fdPath != NULL && fdPathSize > 0)
		strlcpy(fdPath, recordedPath, fdPathSize);
	*_vnode = object;
	*_flags = flags;
	*_index = index;
	return B_OK;
}


/*!	A walk that ended in /proc: the RESOLVE_* refusals of its links, and,
	inside a namespace, exe, cwd and root followed to their objects by
	vnode (procfs.cpp would otherwise open them by a host path).
*/
static status_t
proc_result(renguin_mntns* ns, ns_table* table, uint32 flags,
	renguin_ns_path* result, char* fdPath = NULL, size_t fdPathSize = 0)
{
	if (fdPath != NULL && fdPathSize > 0)
		fdPath[0] = '\0';
	const bool follow = (flags & RENGUIN_NS_FOLLOW) != 0;
	bool plain, magic;
	proc_links(result->proc_path, follow, &plain, &magic);
	if ((flags & RENGUIN_NS_NO_SYMLINKS) != 0 && (plain || magic))
		return B_LINK_LIMIT;
	if ((flags & RENGUIN_NS_NO_MAGICLINKS) != 0 && magic)
		return B_LINK_LIMIT;
	// security review of R3b: a magic link is followed by nd_jump_link(),
	// which refuses scoped walks and, with RESOLVE_NO_XDEV, a jump out of
	// the /proc mount (every object of one is elsewhere): EXDEV
	if (magic && (flags & (RENGUIN_NS_BENEATH | RENGUIN_NS_IN_ROOT
			| RENGUIN_NS_NO_XDEV)) != 0) {
		return EXDEV;
	}
	if (ns == NULL || !follow)
		return B_OK;

	// R5: the team's own /proc/self/fd/<n> of a generated directory is
	// that directory (a bind through the link binds it)
	char generated[RENGUIN_PROC_PATH_MAX];
	if (magic && renguin_proc_fd_generated(result->proc_path, generated,
			sizeof(generated))) {
		strlcpy(result->proc_path, generated, sizeof(result->proc_path));
		return B_OK;
	}

	struct vnode* object;
	uint32 objectFlags;
	int32 index;
	status_t status = proc_object(table, result->proc_path, &object,
		&objectFlags, &index, fdPath, fdPathSize);
	if (status == B_BAD_TYPE)
		return B_OK;		// not one of them: procfs answers
	if (status != B_OK)
		return status;		// never procfs's host path (security review)
	result->in_proc = false;
	result->vnode = object;
	result->mount_id = index >= 0 ? table->mounts[index].id : -1;
	result->flags = objectFlags;
	result->mount_root = index >= 0
		&& same_node(object, table->mounts[index].root);
	return B_OK;
}


status_t
renguin_ns_proc_object(const char* procPath, struct vnode** _vnode,
	uint32* _mountFlags)
{
	renguin_mntns* ns = current_ns();
	if (ns == NULL)
		return B_BAD_VALUE;
	ns_table* table = get_table(ns);
	int32 index;
	status_t status = proc_object(table, procPath, _vnode, _mountFlags,
		&index, NULL, 0);
	table_put(table);
	return status;
}


static status_t
lookup_in(renguin_mntns* ns, int dirfd, const char* path, uint32 flags,
	renguin_ns_path* result)
{
	init_result(result);
	ns_table* table;
	int32 generation = -1;
	if (ns != NULL)
		table = get_table(ns, &generation);
	else {
		// the first table's view (openat2() there)
		status_t status = first_table(&table);
		if (status != B_OK)
			return status;
	}
	struct TablePutter {
		ns_table* table;
		~TablePutter() { table_put(table); }
	} tablePutter = { table };

	walk_context context;
	memset(&context, 0, sizeof(context));
	context.table = table;
	context.flags = flags;
	context.confined = ns != NULL;
	context.start_proc = "";
	status_t status = root_pos(table, &context.root, ns != NULL);
	if (status != B_OK)
		return status;

	// the start: the descriptor, or the working directory; an open /proc
	// directory starts in the table's /proc mount
	struct vnode* startVnode = NULL;
	char procBase[RENGUIN_PROC_PATH_MAX];
	procBase[0] = '\0';
	if ((path[0] != '/' || (flags & RENGUIN_NS_IN_ROOT) != 0)
		&& dirfd != LX_AT_FDCWD
		&& renguin_proc_dir_path(dirfd, procBase, sizeof(procBase))) {
		// the newest whole /proc mount (R3b: binds of /proc directories
		// have other roots); R5: the newest whole /sys one for a /sys
		// directory
		size_t topLength;
		const bool sysDir = is_sys_path(procBase, &topLength);
		int32 procMount = -1;
		for (int32 i = table->count - 1; i >= 0 && procMount < 0; i--) {
			if (table->mounts[i].type == MOUNT_PROC
				&& table->mounts[i].sysfs == sysDir
				&& (table->mounts[i].fs_root == NULL
					|| strcmp(table->mounts[i].fs_root, "/") == 0)) {
				procMount = i;
			}
		}
		if (procMount < 0) {
			pos_put(context.root);
			// R6: a table without a /proc mount (Chromium's empty root,
			// renguin_ns_chroot_empty()): a /proc directory opened before
			// still reaches /proc, as on Linux (the zygote's proc_fd:
			// ProcUtil::HasOpenDirectory(), ThreadHelpers). Inside /proc
			// and /sys only (renguin_proc_path() keeps the joined path
			// there: "../sys/..." from the descriptor reaches /sys, which
			// is less than Linux, where ".." from an outside descriptor
			// reaches the whole tree); a link at the end is followed by
			// vnode as in any walk (proc_result()), one inside the path is
			// not found
			if (path[0] == '\0' || path[0] == '/'
				|| !renguin_proc_path(dirfd, path, result->proc_path,
					sizeof(result->proc_path))) {
				return B_ENTRY_NOT_FOUND;
			}
			result->in_proc = true;
			result->mount_id = -1;
			status_t status = proc_result(ns, table, flags, result);
			if (status != B_OK)
				renguin_ns_path_put(result);
			return status;
		}
		if (path[0] == '\0') {
			pos_put(context.root);
			if ((flags & RENGUIN_NS_EMPTY) == 0)
				return B_ENTRY_NOT_FOUND;
			result->in_proc = true;
			strlcpy(result->proc_path, procBase, sizeof(result->proc_path));
			result->mount_id = table->mounts[procMount].id;
			return B_OK;
		}
		walk_buffers* buffers = (walk_buffers*)malloc(sizeof(walk_buffers));
		if (buffers == NULL) {
			pos_put(context.root);
			return B_NO_MEMORY;
		}
		MemoryDeleter buffersDeleter(buffers);
		walk_pos start = { procMount, NULL, 0 };
		context.start = start;
		context.start_proc = procBase;
		strlcpy(buffers->proc, procBase, sizeof(buffers->proc));
		strlcpy(buffers->path, procBase, sizeof(buffers->path));
		status = walk(context, start, path, result, buffers);
		pos_put(context.root);
		if (status == B_OK && result->in_proc) {
			status = proc_result(ns, table, flags, result, buffers->fd_path,
				sizeof(buffers->fd_path));
		}
		if (status != B_OK)
			renguin_ns_path_put(result);
		return status;
	}
	uint32 startFlags = 0;
	if (path[0] != '/' || (flags & RENGUIN_NS_IN_ROOT) != 0) {
		if (dirfd == LX_AT_FDCWD)
			status = renguin_ns_cwd_vnode(&startVnode, &startFlags);
		else {
			// PR #108 review, third round: the directory and its flags
			// from one lookup of the number
			int pinned = renguin_pin_fd(dirfd);
			status = pinned >= 0 ? vfs_get_vnode_from_fd(pinned, true,
				&startVnode) : pinned;
			if (status == B_FILE_ERROR || status == B_BAD_VALUE)
				status = EBADF;
			if (status == B_OK)
				startFlags = renguin_fd_mount_flags(pinned, true);
			if (pinned >= 0)
				_kern_close(pinned);
		}
		if (status != B_OK) {
			pos_put(context.root);
			return status;
		}
	}
	walk_pos start = { -1, NULL };
	if (startVnode != NULL) {
		start = start_pos(context, generation, startVnode, startFlags);
		vfs_put_vnode(startVnode);
		context.anchor = start.vnode;
	} else
		start = pos_copy(context.root);
	context.start = pos_copy(start);

	if (path[0] == '\0') {
		if ((flags & RENGUIN_NS_EMPTY) == 0) {
			pos_put(start);
			pos_put(context.start);
			pos_put(context.root);
			return B_ENTRY_NOT_FOUND;
		}
		result->vnode = start.vnode;
		result->mount_id = start.mount >= 0 ? table->mounts[start.mount].id
			: -1;
		result->flags = pos_flags(context, start);
		result->mount_root = start.mount >= 0 && same_node(start.vnode,
			table->mounts[start.mount].root);
		pos_put(context.start);
		pos_put(context.root);
		return B_OK;
	}

	walk_buffers* buffers = (walk_buffers*)malloc(sizeof(walk_buffers));
	if (buffers == NULL) {
		pos_put(start);
		pos_put(context.start);
		pos_put(context.root);
		return B_NO_MEMORY;
	}
	MemoryDeleter buffersDeleter(buffers);
	if (path[0] != '/' && (flags & RENGUIN_NS_PATH) != 0
		&& start.vnode != NULL) {
		if (renguin_ns_vnode_path(start.vnode, buffers->path,
				sizeof(buffers->path)) != B_OK) {
			strcpy(buffers->path, "/");
		}
	} else
		strcpy(buffers->path, "/");
	buffers->proc[0] = '\0';

	status = walk(context, start, path, result, buffers);
	pos_put(context.start);
	pos_put(context.root);
	if (status == B_OK && result->in_proc) {
		char linkPath[RENGUIN_PROC_PATH_MAX];
		strlcpy(linkPath, result->proc_path, sizeof(linkPath));
		status = proc_result(ns, table, flags, result, buffers->fd_path,
			sizeof(buffers->fd_path));
		if (status == B_OK && (flags & RENGUIN_NS_PATH) != 0) {
			// R5: a magic link followed: the path is its object's (a new
			// mount through /proc/self/fd/<n> shows in mountinfo where its
			// object is, not as /proc/self/fd/<n>)
			struct stat st;
			if (result->in_proc) {
				if (strcmp(linkPath, result->proc_path) != 0) {
					renguin_ns_proc_path(result->proc_path, buffers->path,
						sizeof(buffers->path));
				}
			} else if (result->vnode != NULL
				&& node_stat(result->vnode, &st) == B_OK) {
				if (S_ISDIR(st.st_mode)) {
					renguin_ns_vnode_path(result->vnode, buffers->path,
						sizeof(buffers->path));
				} else if (buffers->fd_path[0] != '\0') {
					// (PR #108 review, third round: from proc_result()'s
					// lookup of the descriptor)
					strlcpy(buffers->path, buffers->fd_path,
						sizeof(buffers->path));
				} else {
					// no name known (fail closed: an unreachable name)
					strlcpy(buffers->path, "(unreachable)",
						sizeof(buffers->path));
				}
			}
		}
	}
	if (status == B_OK && (flags & RENGUIN_NS_PATH) != 0) {
		result->path = strdup(buffers->path);
		if (result->path == NULL) {
			renguin_ns_path_put(result);
			return B_NO_MEMORY;
		}
	}
	if (status != B_OK)
		renguin_ns_path_put(result);
	return status;
}


static status_t
lookup(int dirfd, const char* path, uint32 flags, renguin_ns_path* result)
{
	return lookup_in(current_ns(), dirfd, path, flags, result);
}


status_t
renguin_ns_lookup(int dirfd, const char* path, uint32 flags,
	renguin_ns_path* result)
{
	return lookup(dirfd, path, flags, result);
}


status_t
renguin_ns_user_lookup(int dirfd, uint64 userPath, uint32 flags,
	renguin_ns_path* result)
{
	init_result(result);
	char* path = (char*)malloc(B_PATH_NAME_LENGTH);
	if (path == NULL)
		return B_NO_MEMORY;
	MemoryDeleter pathDeleter(path);
	ssize_t length = renguin_copy_string_in(path, userPath,
		B_PATH_NAME_LENGTH);
	if (length < 0)
		return length;
	return lookup(dirfd, path, flags, result);
}


int
renguin_ns_node_fd(struct vnode* vnode)
{
	return vfs_open_vnode_any(vnode, O_RDONLY | O_CLOEXEC, true);
}


int
renguin_ns_dir_fd(const renguin_ns_path* result)
{
	if (result->dir == NULL)
		return B_ENTRY_NOT_FOUND;
	return renguin_ns_node_fd(result->dir);
}


int
renguin_install_kernel_fd(int kernelFD, bool closeOnExec)
{
	file_descriptor* descriptor = get_fd(get_current_io_context(true),
		kernelFD);
	if (descriptor == NULL)
		return B_FILE_ERROR;
	io_context* context = get_current_io_context(false);
	rw_lock_write_lock(&context->lock);
	int fd = new_fd(context, descriptor);
	if (fd >= 0) {
		fd_set_close_on_exec(context, fd, closeOnExec);
		fd_set_close_on_fork(context, fd, false);
	}
	rw_lock_write_unlock(&context->lock);
	if (fd < 0)
		put_fd(descriptor);
	_kern_close(kernelFD);
	return fd;
}


/*!	PR #108 review, second round: renguin_install_kernel_fd() with the
	open's marks applied to the descriptor before it is published in the
	team's table: its mount's flags (renguin_fd_mount_flags()) and, with
	\a record, the mount and the namespace path (\a path, NULL: none) its
	open resolved. The kernel's table is the calling thread's team's too,
	but only this call knows \a kernelFD's number before it is closed.
*/
static void mark_descriptor(file_descriptor* descriptor,
	uint32 mountFlags);
static void note_descriptor(file_descriptor* descriptor, const char* path,
	int32 mountID);


static status_t
mark_kernel_fd(int kernelFD, uint32 mountFlags, bool record,
	const char* path, int32 mountID)
{
	file_descriptor* descriptor = get_fd(get_current_io_context(true),
		kernelFD);
	if (descriptor == NULL)
		return B_FILE_ERROR;
	mark_descriptor(descriptor, mountFlags);
	if (record)
		note_descriptor(descriptor, path, mountID);
	put_fd(descriptor);
	return B_OK;
}


int
renguin_install_kernel_fd_marked(int kernelFD, bool closeOnExec,
	uint32 mountFlags, bool record, const char* path, int32 mountID)
{
	status_t status = mark_kernel_fd(kernelFD, mountFlags, record, path,
		mountID);
	if (status != B_OK) {
		_kern_close(kernelFD);
		return status;
	}
	return renguin_install_kernel_fd(kernelFD, closeOnExec);
}


// #pragma mark - R5: the mounts and paths of descriptors of files


/*!	R5, PR #108 review: what a namespace's open() of a file (not a
	directory) resolved, kept with its open file description
	(file_descriptor::personality_record; freed with the descriptor, shared
	by dup(), fork() and SCM_RIGHTS as the description is): the mount, for
	a bind through /proc/self/fd/<n> (a file has no ".." to find it by),
	and, for an O_PATH open, the namespace path its link reads
	(bubblewrap names each bind's destination so). **Deviation:** the path
	is the one at the open; a rename afterwards is not followed (names
	only: the mount and the vnode stay right).
*/
struct fd_record {
	int32	mount_id;		// the mount the open resolved through
	char	path[1];		// "" when not kept
};


/*!	PR #108 review, second round: on \a descriptor itself, before it is
	published in the team's table (renguin_install_kernel_fd_marked()):
	once a descriptor number is in the table, sibling threads can close it
	and give the number to another open, so a note made by number could
	land on another open file description.
*/
static void
note_descriptor(file_descriptor* descriptor, const char* path, int32 mountID)
{
	size_t length = path != NULL && path[0] == '/' ? strlen(path) : 0;
	fd_record* record = (fd_record*)malloc(sizeof(fd_record) + length);
	if (record == NULL)
		return;
	record->mount_id = mountID;
	memcpy(record->path, path != NULL ? path : "", length);
	record->path[length] = '\0';
	if (atomic_pointer_test_and_set(&descriptor->personality_record,
			(void*)record, (void*)NULL) != NULL) {
		free(record);
	}
}


bool
renguin_ns_fd_path(int fd, char* buffer, size_t size, bool kernel)
{
	file_descriptor* descriptor = get_fd(get_current_io_context(kernel), fd);
	if (descriptor == NULL)
		return false;
	const fd_record* record = (const fd_record*)atomic_pointer_get(
		&descriptor->personality_record);
	bool found = record != NULL && record->path[0] != '\0';
	if (found)
		strlcpy(buffer, record->path, size);
	put_fd(descriptor);
	return found;
}


//! The mount the namespace's open() of \a fd resolved through (-1: none)
int32
renguin_ns_fd_mount(int fd, bool kernel)
{
	file_descriptor* descriptor = get_fd(get_current_io_context(kernel), fd);
	if (descriptor == NULL)
		return -1;
	const fd_record* record = (const fd_record*)atomic_pointer_get(
		&descriptor->personality_record);
	int32 mountID = record != NULL ? record->mount_id : -1;
	put_fd(descriptor);
	return mountID;
}


int
renguin_pin_fd(int fd)
{
	int kernelFD = dup_foreign_fd(thread_get_current_thread()->team->id, fd,
		true);
	return kernelFD >= 0 ? kernelFD
		: kernelFD == B_FILE_ERROR || kernelFD == B_BAD_VALUE ? EBADF
		: kernelFD;
}


uint32
renguin_fd_mount_flags(int fd, bool kernel)
{
	file_descriptor* descriptor = get_fd(get_current_io_context(kernel), fd);
	if (descriptor == NULL)
		return 0;
	int32 mode = descriptor->open_mode;
	put_fd(descriptor);
	uint32 flags = 0;
	if ((mode & RENGUIN_FD_MNT_KNOWN) != 0)
		flags |= RENGUIN_MNT_KNOWN;
	if ((mode & RENGUIN_FD_MNT_RDONLY) != 0)
		flags |= RENGUIN_MNT_RDONLY;
	if ((mode & RENGUIN_FD_MNT_NOEXEC) != 0)
		flags |= RENGUIN_MNT_NOEXEC;
	if ((mode & RENGUIN_FD_MNT_NOSUID) != 0)
		flags |= RENGUIN_MNT_NOSUID;
	if ((mode & RENGUIN_FD_MNT_NODEV) != 0)
		flags |= RENGUIN_MNT_NODEV;
	return flags;
}


//! Marks \a descriptor (not yet published) with the mount's flags.
static void
mark_descriptor(file_descriptor* descriptor, uint32 mountFlags)
{
	int32 bits = 0;
	if ((mountFlags & (RENGUIN_MNT_RDONLY | RENGUIN_MNT_NOCREATE))
			== RENGUIN_MNT_RDONLY) {
		// (R3b: a devpts or mqueue mount refuses names, not the files'
		// own changes: its descriptors are not read-only)
		bits |= RENGUIN_FD_MNT_RDONLY;
	}
	if ((mountFlags & RENGUIN_MNT_NOEXEC) != 0)
		bits |= RENGUIN_FD_MNT_NOEXEC;
	if ((mountFlags & RENGUIN_MNT_NOSUID) != 0)
		bits |= RENGUIN_FD_MNT_NOSUID;
	if ((mountFlags & RENGUIN_MNT_NODEV) != 0)
		bits |= RENGUIN_FD_MNT_NODEV;
	// R3b: opened through a namespace's walk, even with none of the flags
	bits |= RENGUIN_FD_MNT_KNOWN;
	atomic_or(&descriptor->open_mode, bits);
}


// #pragma mark - paths of vnodes


/*!	The namespace path of the directory \a vnode: its mount's path and the
	host path below the mount's root. "(unreachable)" and the host path
	for one under no mount, as Linux's getcwd() says for a directory
	outside the root.
*/
static status_t
ns_path_of(ns_table* table, struct vnode* vnode, char* buffer, size_t size)
{
	char* host = (char*)malloc(B_PATH_NAME_LENGTH * 2);
	if (host == NULL)
		return B_NO_MEMORY;
	MemoryDeleter hostDeleter(host);
	char* rootHost = host + B_PATH_NAME_LENGTH;

	dev_t device;
	ino_t node;
	node_ref_of(vnode, &device, &node);
	status_t status = vfs_entry_ref_to_path(device, node, NULL, true, host,
		B_PATH_NAME_LENGTH);
	if (status != B_OK)
		return status;

	int32 index = containing_mount(table, vnode);
	if (index < 0) {
		snprintf(buffer, size, "(unreachable)%s", host);
		return B_OK;
	}
	const ns_mount& mount = table->mounts[index];
	if (mount.root == NULL)
		return B_ENTRY_NOT_FOUND;
	status = vfs_entry_ref_to_path(mount.root_device, mount.root_node, NULL,
		true, rootHost, B_PATH_NAME_LENGTH);
	if (status != B_OK)
		return status;
	size_t rootLength = strlen(rootHost);
	const char* below = host;
	if (strcmp(rootHost, "/") == 0)
		rootLength = 0;
	if (strncmp(host, rootHost, rootLength) == 0)
		below = host + rootLength;
	if (strcmp(below, "/") == 0) {
		// R5: the mount's root itself, on a volume whose root's path is
		// "/" (Renguin's tmpfs): no "<mount>/" with a trailing slash
		// (relative names below it became "<mount>//name", and pivot_root()
		// made them "//name": bubblewrap could not find its binds)
		below = "";
	}
	const char* mountPath = mount.path != NULL ? mount.path : "/";
	if (below[0] == '\0')
		strlcpy(buffer, mountPath, size);
	else if (strcmp(mountPath, "/") == 0)
		strlcpy(buffer, below, size);
	else
		snprintf(buffer, size, "%s%s", mountPath, below);
	return B_OK;
}


/*!	The path of the directory \a vnode as the calling team sees it: from
	its root (R3b: a chroot() root cuts its path off; a directory outside
	it is "(unreachable)", as Linux's d_path()).
*/
status_t
renguin_ns_vnode_path(struct vnode* vnode, char* buffer, size_t size)
{
	renguin_mntns* ns = current_ns();
	if (ns == NULL)
		return B_BAD_VALUE;
	ns_table* table = get_table(ns);
	struct TablePutter {
		ns_table* table;
		~TablePutter() { table_put(table); }
	} tablePutter = { table };
	status_t status = ns_path_of(table, vnode, buffer, size);
	struct vnode* root;
	int32 rootMount;
	if (status != B_OK || strncmp(buffer, "(unreachable)", 13) == 0
		|| !team_root(&root, &rootMount)) {
		return status;
	}
	char* rootPath = (char*)malloc(B_PATH_NAME_LENGTH);
	if (rootPath == NULL) {
		vfs_put_vnode(root);
		return B_NO_MEMORY;
	}
	MemoryDeleter rootPathDeleter(rootPath);
	status = ns_path_of(table, root, rootPath, B_PATH_NAME_LENGTH);
	bool below = status == B_OK && is_below(vnode, root);
	vfs_put_vnode(root);
	if (status != B_OK)
		return status;
	size_t length = strlen(rootPath);
	if (strcmp(rootPath, "/") == 0) {
		// the root's own path is "/": nothing to cut
	} else if (below && strncmp(buffer, rootPath, length) == 0
		&& (buffer[length] == '/' || buffer[length] == '\0')) {
		if (buffer[length] == '\0')
			strlcpy(buffer, "/", size);
		else
			memmove(buffer, buffer + length, strlen(buffer + length) + 1);
	} else {
		char* copy = strdup(buffer);
		if (copy == NULL)
			return B_NO_MEMORY;
		snprintf(buffer, size, "(unreachable)%s", copy);
		free(copy);
	}
	return B_OK;
}


/*!	R5: the path, as the calling team sees it, of the generated directory
	\a procPath ("/proc/..." or "/sys/..."): below the generated mount that
	shows the longest part of it (the newest of those). bubblewrap names
	the destination of each bind it makes by readlink() of
	/proc/self/fd/<n>, and finds that path in mountinfo; its covers of
	/proc/sys and Flatpak's binds of /sys directories are such places.
	**Deviation:** a descriptor of a generated directory remembers no
	mount, so one opened through an older mount of the same place is
	named through the newest.
*/
status_t
renguin_ns_proc_path(const char* procPath, char* buffer, size_t size)
{
	renguin_mntns* ns = current_ns();
	if (ns == NULL)
		return B_BAD_VALUE;
	ns_table* table = get_table(ns);
	struct TablePutter {
		ns_table* table;
		~TablePutter() { table_put(table); }
	} tablePutter = { table };
	size_t topLength;
	const bool sys = is_sys_path(procPath, &topLength);
	int32 best = -1;
	size_t bestLength = 0;
	char base[RENGUIN_PROC_PATH_MAX];
	for (int32 i = table->count - 1; i >= 0; i--) {
		const ns_mount& mount = table->mounts[i];
		if (mount.type != MOUNT_PROC || mount.sysfs != sys)
			continue;
		proc_base(mount, base, sizeof(base));
		size_t length = strlen(base);
		if (strncmp(procPath, base, length) == 0
			&& (procPath[length] == '/' || procPath[length] == '\0')
			&& length > bestLength) {
			best = i;
			bestLength = length;
		}
	}
	if (best < 0)
		return B_ENTRY_NOT_FOUND;
	const char* mountPath = table->mounts[best].path != NULL
		? table->mounts[best].path : "/";
	const char* rest = procPath + bestLength;
	if (strcmp(mountPath, "/") == 0)
		strlcpy(buffer, rest[0] != '\0' ? rest : "/", size);
	else
		snprintf(buffer, size, "%s%s", mountPath, rest);

	// from the team's root, as renguin_ns_vnode_path()
	struct vnode* root;
	int32 rootMount;
	if (!team_root(&root, &rootMount))
		return B_OK;
	char* rootPath = (char*)malloc(B_PATH_NAME_LENGTH);
	if (rootPath == NULL) {
		vfs_put_vnode(root);
		return B_NO_MEMORY;
	}
	MemoryDeleter rootPathDeleter(rootPath);
	status_t status = ns_path_of(table, root, rootPath, B_PATH_NAME_LENGTH);
	vfs_put_vnode(root);
	if (status != B_OK)
		return status;
	size_t length = strlen(rootPath);
	if (strcmp(rootPath, "/") == 0)
		return B_OK;
	if (strncmp(buffer, rootPath, length) == 0
		&& (buffer[length] == '/' || buffer[length] == '\0')) {
		if (buffer[length] == '\0')
			strlcpy(buffer, "/", size);
		else
			memmove(buffer, buffer + length, strlen(buffer + length) + 1);
		return B_OK;
	}
	char* copy = strdup(buffer);
	if (copy == NULL)
		return B_NO_MEMORY;
	snprintf(buffer, size, "(unreachable)%s", copy);
	free(copy);
	return B_OK;
}


status_t
renguin_ns_root_vnode(struct vnode** _vnode)
{
	renguin_mntns* ns = current_ns();
	if (ns == NULL)
		return B_ENTRY_NOT_FOUND;
	// the team's root (R3b: chroot() and pivot_root() move it)
	int32 rootMount;
	if (team_root(_vnode, &rootMount))
		return B_OK;
	ns_table* table = get_table(ns);
	status_t status = B_ENTRY_NOT_FOUND;
	int32 index = root_index(table);
	if (index >= 0 && table->mounts[index].root != NULL) {
		*_vnode = table->mounts[index].root;
		vfs_acquire_vnode(*_vnode);
		status = B_OK;
	}
	table_put(table);
	return status;
}


int64
renguin_ns_getcwd(char* buffer, size_t size)
{
	dev_t device;
	ino_t node;
	struct vnode* cwd;
	status_t status = vfs_get_cwd(&device, &node);
	if (status == B_OK)
		status = vfs_get_vnode(device, node, true, &cwd);
	if (status != B_OK)
		return renguin_encode(status);
	status = renguin_ns_vnode_path(cwd, buffer, size);
	vfs_put_vnode(cwd);
	if (status != B_OK)
		return renguin_encode(status);
	return strlen(buffer) + 1;
}


// #pragma mark - open


/*!	open() and openat2() inside a namespace, and openat2() in the first
	table (its view, first_table()). \a resolve is RENGUIN_NS_* walk
	flags from RESOLVE_*. Read-only mounts refuse writing opens of files,
	O_TRUNC and the creation of a name (EROFS); nodev ones the opening of
	devices (EACCES). The descriptor keeps the mount's flags
	(renguin_install_kernel_fd_marked(), before it is published).
*/
int64
renguin_ns_open(int dirfd, uint64 userPath, uint64 flags, uint64 mode,
	uint32 resolve)
{
	const bool create = (flags & LX_O_CREAT) != 0;
	const bool exclusive = create && (flags & LX_O_EXCL) != 0;
	const uint64 access = flags & LX_O_ACCMODE;
	const bool pathOnly = (flags & LX_O_PATH) == LX_O_PATH;
	const bool write = !pathOnly
		&& (access == LX_O_WRONLY || access == LX_O_RDWR);
	const bool closeOnExec = (flags & LX_O_CLOEXEC) != 0;

	uint32 walkFlags = resolve;
	if (create)
		walkFlags |= RENGUIN_NS_CREATE;
	if (pathOnly)
		walkFlags |= RENGUIN_NS_PATH;	// R5: the descriptor's record
	if ((flags & LX_O_NOFOLLOW) == 0 && !exclusive)
		walkFlags |= RENGUIN_NS_FOLLOW;

	for (int attempt = 0; attempt < 4; attempt++) {
		renguin_ns_path found;
		status_t status = renguin_ns_user_lookup(dirfd, userPath, walkFlags,
			&found);
		if (status != B_OK)
			return renguin_encode(status);
		struct Putter {
			renguin_ns_path* path;
			~Putter() { renguin_ns_path_put(path); }
		} putter = { &found };

		if (found.in_proc) {
			if (exclusive) {
				// O_CREAT | O_EXCL of an existing /proc entry (the walk did
				// not follow it): EEXIST, as Linux; never procfs's open of
				// what a link leads to (security review of R3a)
				struct stat st;
				if (renguin_proc_stat(found.proc_path, false, &st) == 0)
					return -LX_EEXIST;
			}
			if ((resolve & (RENGUIN_NS_NO_MAGICLINKS | RENGUIN_NS_NO_SYMLINKS))
					!= 0) {
				// the walk cannot tell a magic link at the end; procfs
				// does: refuse links there
				char target[8];
				if (renguin_proc_readlink(found.proc_path, target,
						sizeof(target)) >= 0
					&& (flags & LX_O_NOFOLLOW) == 0) {
					return -LX_ELOOP;
				}
			}
			return renguin_proc_open(found.proc_path, flags);
		}

		if (found.vnode == NULL) {
			// a new name
			if (!create || found.dir == NULL)
				return -LX_ENOENT;
			if ((found.dir_flags & RENGUIN_MNT_RDONLY) != 0)
				return renguin_ns_rofs_error(found.dir_flags);
			if ((flags & LX_O_DIRECTORY) != 0)
				return -LX_EISDIR;
			int kernelDir = renguin_ns_dir_fd(&found);
			if (kernelDir < 0)
				return renguin_encode(kernelDir);
			int haikuFlags = open_flags_to_haiku(flags) | O_CREAT | O_EXCL
				| O_NOFOLLOW;
			haikuFlags &= ~O_TRUNC;
			int kernelFD = _kern_open(kernelDir, found.name, haikuFlags,
				(int)(mode & 07777 & ~renguin_current_umask()));
			_kern_close(kernelDir);
			if (kernelFD == B_FILE_EXISTS && !exclusive)
				continue;		// made meanwhile: open what is there now
			if (kernelFD < 0)
				return renguin_encode(kernelFD);
			// PR #108 review: a new file's mount is its directory's; the
			// marks go on the descriptor before it is published
			int fd = renguin_install_kernel_fd_marked(kernelFD, closeOnExec,
				found.dir_flags, true, NULL, found.dir_mount_id);
			return fd >= 0 ? fd : renguin_encode(fd);
		}

		if (exclusive)
			return -LX_EEXIST;
		struct stat st;
		status = vfs_stat_vnode(found.vnode, &st);
		if (status != B_OK)
			return renguin_encode(status);
		if (S_ISLNK(st.st_mode) && !pathOnly)
			return -LX_ELOOP;
		if ((flags & LX_O_DIRECTORY) != 0 && !S_ISDIR(st.st_mode))
			return -LX_ENOTDIR;
		if (S_ISDIR(st.st_mode) && (write || (create && !pathOnly)))
			return -LX_EISDIR;
		const bool special = S_ISCHR(st.st_mode) || S_ISBLK(st.st_mode)
			|| S_ISFIFO(st.st_mode) || S_ISSOCK(st.st_mode);
		if ((found.flags & RENGUIN_MNT_RDONLY) != 0 && !special && !pathOnly
			&& (write || (flags & LX_O_TRUNC) != 0)) {
			return -LX_EROFS;
		}
		if ((found.flags & RENGUIN_MNT_NODEV) != 0 && !pathOnly
			&& (S_ISCHR(st.st_mode) || S_ISBLK(st.st_mode))) {
			return -LX_EACCES;
		}
		if (S_ISSOCK(st.st_mode) && !pathOnly)
			return -LX_ENXIO;
		// step 2c (security model 6.2, "Devices"): a team in a later table
		// opens only the device classes of the allowlist (devices.cpp); an
		// O_PATH descriptor opens nothing
		const bool laterTable = renguin_ns_active();
		const bool confined = laterTable
			|| renguin_confined(renguin_current_confinement());
		if (!pathOnly && confined && !renguin_device_open_allowed(st,
				laterTable, found.pty_of != NULL)) {
			return -LX_EACCES;
		}

		int haikuFlags = open_flags_to_haiku(flags)
			& ~(O_CREAT | O_EXCL | O_NOFOLLOW | O_DIRECTORY);
		if (pathOnly)
			haikuFlags = O_RDONLY | (closeOnExec ? O_CLOEXEC : 0);
		if (pathOnly && S_ISLNK(st.st_mode)) {
			// O_PATH | O_NOFOLLOW of a link: Haiku cannot open a link;
			// its directory stands in, as before (path.cpp's first table)
			return -LX_ELOOP;
		}
		// R5: O_PATH of a device, FIFO or socket is a descriptor that does
		// not open it, as on Linux (their open acts: /dev/tty without a
		// controlling terminal is EPERM, a FIFO's blocks; bubblewrap binds
		// /dev/tty through such a descriptor). A regular file's O_PATH stays
		// the read-only open it was (programs read through it; Linux would
		// say EBADF).
		// PR #108 review, second round: a kernel descriptor, marked (its
		// mount's flags; for a file, R5: its mount and, for O_PATH, its
		// path) before it is published in the team's table
		int kernelFD = pathOnly && special
			? vfs_open_vnode_path(found.vnode, haikuFlags, true)
			: vfs_open_vnode_any(found.vnode, haikuFlags, true);
		if (kernelFD < 0)
			return renguin_encode(kernelFD);
		status_t marked = mark_kernel_fd(kernelFD, found.flags,
			!S_ISDIR(st.st_mode), pathOnly ? found.path : NULL,
			found.mount_id);
		if (marked == B_OK && found.pty_of != NULL && !pathOnly
			&& !renguin_devpts_holds(found.pty_of, kernelFD)) {
			// step 2c review: the pty was closed after the lookup, and its
			// Haiku index may be another session's now
			marked = B_PERMISSION_DENIED;
		}
		if (marked == B_OK && found.devpts != NULL && !pathOnly) {
			// R3b: a pty of this devpts instance (its ptmx); also before
			// the descriptor is published (second round of the review)
			int64 number = renguin_devpts_register(found.devpts, kernelFD,
				true);
			if (number < 0) {
				_kern_close(kernelFD);
				return number;
			}
		}
		if (marked != B_OK) {
			_kern_close(kernelFD);
			return renguin_encode(marked);
		}
		int fd = renguin_install_kernel_fd(kernelFD, closeOnExec);
		return fd >= 0 ? fd : renguin_encode(fd);
	}
	return -LX_EEXIST;
}


// #pragma mark - openat2


struct linux_open_how {
	uint64	flags;
	uint64	mode;
	uint64	resolve;
};


/*!	openat2() (Linux 5.6): open() with a structure, unknown flags refused,
	and the RESOLVE_* walk flags, which the walk above implements; also in
	the first table, whose view it then walks (no fall-through to Haiku's
	tree but /boot, /dev and /proc). copy_struct_from_user(): a smaller
	structure than version 0 is EINVAL, a larger one with a non-zero tail
	E2BIG.
*/
int64
renguin_sys_openat2(int dirfd, uint64 path, uint64 userHow, uint64 size)
{
	if (size < sizeof(linux_open_how))
		return -LX_EINVAL;
	if (size > 4096)
		return -LX_E2BIG;
	linux_open_how how;
	if (renguin_copy_in(&how, userHow, sizeof(how)) != B_OK)
		return -LX_EFAULT;
	for (uint64 offset = sizeof(how); offset < size; offset++) {
		uint8 byte;
		if (renguin_copy_in(&byte, userHow + offset, 1) != B_OK)
			return -LX_EFAULT;
		if (byte != 0)
			return -LX_E2BIG;
	}

	// build_open_flags(): every flag known, none in the upper half
	const uint64 known = LX_O_ACCMODE | LX_O_CREAT | LX_O_EXCL | LX_O_NOCTTY
		| LX_O_TRUNC | LX_O_APPEND | LX_O_NONBLOCK | LX_O_DSYNC | 020000
			/* FASYNC */
		| LX_O_DIRECT | LX_O_LARGEFILE | LX_O_DIRECTORY | LX_O_NOFOLLOW
		| LX_O_NOATIME | LX_O_CLOEXEC | LX_O_SYNC | LX_O_PATH | LX_O_TMPFILE;
	if ((how.flags & ~known) != 0)
		return -LX_EINVAL;
	if ((how.resolve & ~(uint64)(LX_RESOLVE_NO_XDEV | LX_RESOLVE_NO_MAGICLINKS
			| LX_RESOLVE_NO_SYMLINKS | LX_RESOLVE_BENEATH | LX_RESOLVE_IN_ROOT
			| LX_RESOLVE_CACHED)) != 0) {
		return -LX_EINVAL;
	}
	if ((how.resolve & LX_RESOLVE_BENEATH) != 0
		&& (how.resolve & LX_RESOLVE_IN_ROOT) != 0) {
		return -LX_EINVAL;
	}
	if ((how.flags & (LX_O_CREAT | LX_O_TMPFILE)) != 0) {
		if ((how.mode & ~(uint64)07777) != 0)
			return -LX_EINVAL;
	} else if (how.mode != 0)
		return -LX_EINVAL;
	if ((how.flags & LX_O_TMPFILE) == LX_O_TMPFILE)
		return -LX_EOPNOTSUPP;
	if ((how.flags & LX_O_PATH) == LX_O_PATH
		&& (how.flags & ~(uint64)(LX_O_PATH | LX_O_DIRECTORY | LX_O_NOFOLLOW
			| LX_O_CLOEXEC)) != 0) {
		return -LX_EINVAL;
	}
	if ((how.resolve & LX_RESOLVE_CACHED) != 0) {
		// Renguin has no cached-only walk: "would block", which callers
		// take as "try again without" (Linux does for any walk it cannot
		// finish from its caches)
		return -LX_EAGAIN;
	}

	uint32 resolve = 0;
	if ((how.resolve & LX_RESOLVE_NO_XDEV) != 0)
		resolve |= RENGUIN_NS_NO_XDEV;
	if ((how.resolve & LX_RESOLVE_NO_MAGICLINKS) != 0)
		resolve |= RENGUIN_NS_NO_MAGICLINKS;
	if ((how.resolve & LX_RESOLVE_NO_SYMLINKS) != 0)
		resolve |= RENGUIN_NS_NO_SYMLINKS | RENGUIN_NS_NO_MAGICLINKS;
	if ((how.resolve & LX_RESOLVE_BENEATH) != 0)
		resolve |= RENGUIN_NS_BENEATH;
	if ((how.resolve & LX_RESOLVE_IN_ROOT) != 0)
		resolve |= RENGUIN_NS_IN_ROOT;

	if (resolve == 0 && !renguin_ns_active())
		return renguin_sys_openat(dirfd, path, how.flags, how.mode);
	if ((how.flags & LX_O_NOFOLLOW) != 0
		&& (resolve & RENGUIN_NS_NO_SYMLINKS) != 0) {
		// a final link is ELOOP either way
	}
	return renguin_ns_open(dirfd, path, how.flags, how.mode, resolve);
}


// #pragma mark - file handles


/*!	open_by_handle_at(): refused (EPERM) for every caller, as for an
	unprivileged one on Linux (it needs CAP_DAC_READ_SEARCH in the first
	user namespace): it opens a file by its handle, with no walk, and is the
	classic way out of a mount namespace (section 4.3). **Deviation:** a
	Linux root team in the first table is refused too; the arguments are
	not looked at first.
*/
int64
renguin_sys_open_by_handle_at(int mountfd, uint64 handle, uint64 flags)
{
	(void)mountfd;
	(void)handle;
	(void)flags;
	return -LX_EPERM;
}


/*!	name_to_handle_at(): EOPNOTSUPP, as Linux says for a file system that
	cannot export handles (section 7); its flags are checked first.
*/
int64
renguin_sys_name_to_handle_at(int dirfd, uint64 path, uint64 handle,
	uint64 mountID, uint64 flags)
{
	(void)dirfd;
	(void)path;
	(void)handle;
	(void)mountID;
	if ((flags & ~(uint64)(LX_AT_SYMLINK_FOLLOW | LX_AT_EMPTY_PATH
			| 0x200 /* AT_HANDLE_FID */)) != 0) {
		return -LX_EINVAL;
	}
	return -LX_EOPNOTSUPP;
}


// #pragma mark - mount(2) and umount2(2)


/*!	may_mount(): CAP_SYS_ADMIN in the user namespace that owns the calling
	team's mount namespace. The first table is Haiku's tree and cannot be
	changed from a Linux program (EPERM). **Deviation:** Linux lets a
	process holding CAP_SYS_ADMIN in the first user namespace mount there.
*/
static bool
may_mount(renguin_mntns* ns)
{
	return ns != NULL && renguin_userns_capable(LX_CAP_SYS_ADMIN, ns->owner);
}


//! Linux's mnt_flags of a mount(2) call (path_mount()).
static uint32
mnt_flags_of(uint64 flags)
{
	uint32 result = 0;
	if ((flags & LX_MS_NOATIME) == 0)
		result |= MNT_RELATIME;
	if ((flags & LX_MS_NOSUID) != 0)
		result |= RENGUIN_MNT_NOSUID;
	if ((flags & LX_MS_NODEV) != 0)
		result |= RENGUIN_MNT_NODEV;
	if ((flags & LX_MS_NOEXEC) != 0)
		result |= RENGUIN_MNT_NOEXEC;
	if ((flags & LX_MS_NOATIME) != 0)
		result |= MNT_NOATIME;
	if ((flags & LX_MS_NODIRATIME) != 0)
		result |= MNT_NODIRATIME;
	if ((flags & LX_MS_STRICTATIME) != 0)
		result &= ~(MNT_RELATIME | MNT_NOATIME);
	if ((flags & LX_MS_RDONLY) != 0)
		result |= RENGUIN_MNT_RDONLY;
	return result;
}


//! can_change_locked_flags()
static bool
can_change_locked_flags(uint32 old, uint32 wanted)
{
	if ((old & MNT_LOCK_RDONLY) != 0 && (wanted & RENGUIN_MNT_RDONLY) == 0)
		return false;
	if ((old & MNT_LOCK_NODEV) != 0 && (wanted & RENGUIN_MNT_NODEV) == 0)
		return false;
	if ((old & MNT_LOCK_NOSUID) != 0 && (wanted & RENGUIN_MNT_NOSUID) == 0)
		return false;
	if ((old & MNT_LOCK_NOEXEC) != 0 && (wanted & RENGUIN_MNT_NOEXEC) == 0)
		return false;
	if ((old & MNT_LOCK_ATIME) != 0
		&& (old & MNT_ATIME_MASK) != (wanted & MNT_ATIME_MASK)) {
		return false;
	}
	return true;
}


//! The index in \a table of the mount with \a id; -1 when gone.
static int32
find_mount(const ns_table* table, int32 id)
{
	return id >= 0 ? index_of(table, id) : -1;
}


/*!	Whether \a child's mount point is at or below the place (\a vnode, or
	the /proc path \a procPath when \a parent is a /proc mount) in the
	mount \a parent: is_subdir() of copy_tree() and has_locked_children().
*/
static bool
mounted_below(const ns_table* table, const ns_mount& child, int32 parent,
	struct vnode* vnode, const char* procPath)
{
	if (child.parent_id != table->mounts[parent].id)
		return false;
	if (child.point_proc != NULL) {
		if (procPath == NULL)
			return false;
		size_t length = strlen(procPath);
		while (length > 1 && procPath[length - 1] == '/')
			length--;
		return strncmp(child.point_proc, procPath, length) == 0
			&& (child.point_proc[length] == '/'
				|| child.point_proc[length] == '\0');
	}
	if (procPath != NULL || vnode == NULL)
		return false;
	if (child.point == NULL) {
		// named in the parent's root directory
		return same_node(vnode, table->mounts[parent].root);
	}
	return is_below(child.point, vnode);
}


/*!	Marks in \a below the mounts at or below the place (\a vnode or
	\a procPath in \a mount), and below those (the tree copy_tree() copies);
	the number marked.
*/
static int32
mark_below(const ns_table* table, int32 mount, struct vnode* vnode,
	const char* procPath, bool* below)
{
	for (int32 i = 0; i < table->count; i++) {
		if (i != mount && mounted_below(table, table->mounts[i], mount, vnode,
				procPath)) {
			below[i] = true;
		}
	}
	bool changed = true;
	while (changed) {
		changed = false;
		for (int32 i = 0; i < table->count; i++) {
			if (below[i])
				continue;
			int32 parent = index_of(table, table->mounts[i].parent_id);
			if (parent >= 0 && below[parent]) {
				below[i] = true;
				changed = true;
			}
		}
	}
	int32 count = 0;
	for (int32 i = 0; i < table->count; i++) {
		if (below[i])
			count++;
	}
	return count;
}


//! A mount's path \a path after its place moved from \a from to \a to.
static char*
moved_path(const char* path, const char* from, const char* to)
{
	char* result = (char*)malloc(B_PATH_NAME_LENGTH);
	if (result == NULL)
		return NULL;
	size_t length = strlen(from);
	const char* tail = path;
	if (strcmp(from, "/") == 0)
		length = 0;
	if (strncmp(path, from, length) == 0
		&& (path[length] == '/' || path[length] == '\0')) {
		tail = path + length;
	}
	if (tail[0] == '\0')
		strlcpy(result, to, B_PATH_NAME_LENGTH);
	else if (strcmp(to, "/") == 0)
		strlcpy(result, tail, B_PATH_NAME_LENGTH);
	else
		snprintf(result, B_PATH_NAME_LENGTH, "%s%s", to, tail);
	return result;
}


/*!	copy_tree(): copies of the mounts \a below marks into \a fresh, with new
	IDs; a child of \a sourceMount hangs off \a topID, and the paths move
	from below \a sourcePath to below \a topPath.
*/
static status_t
copy_below(ns_table* fresh, const ns_table* table, const bool* below,
	int32 sourceMount, int32 topID, const char* sourcePath,
	const char* topPath)
{
	int32* ids = (int32*)malloc(sizeof(int32) * (table->count + 1));
	if (ids == NULL)
		return B_NO_MEMORY;
	for (int32 i = 0; i < table->count; i++)
		ids[i] = below[i] ? new_mount_id() : -1;
	for (int32 i = 0; i < table->count; i++) {
		if (!below[i])
			continue;
		ns_mount& copy = fresh->mounts[fresh->count];
		if (!mount_copy(copy, table->mounts[i])) {
			free(ids);
			return B_NO_MEMORY;
		}
		fresh->count++;
		copy.id = ids[i];
		int32 parent = index_of(table, table->mounts[i].parent_id);
		copy.parent_id = parent == sourceMount ? topID : ids[parent];
		char* path = moved_path(table->mounts[i].path != NULL
			? table->mounts[i].path : "/", sourcePath, topPath);
		if (path == NULL) {
			free(ids);
			return B_NO_MEMORY;
		}
		free(copy.path);
		copy.path = path;
	}
	free(ids);
	return B_OK;
}


//! The kind of a file (S_IFDIR or not) at a walk's result.
static status_t
result_is_dir(const renguin_ns_path& path, bool* _isDir)
{
	struct stat st;
	status_t status;
	if (path.in_proc) {
		int64 result = renguin_proc_stat(path.proc_path, true, &st);
		status = result < 0 ? B_ENTRY_NOT_FOUND : B_OK;
	} else if (path.vnode != NULL)
		status = vfs_stat_vnode(path.vnode, &st);
	else
		status = B_ENTRY_NOT_FOUND;
	if (status == B_OK)
		*_isDir = S_ISDIR(st.st_mode);
	return status;
}


//! A /proc path without a trailing slash (a mount's place or root).
static char*
proc_place(const char* procPath)
{
	char* place = strdup(procPath);
	if (place == NULL)
		return NULL;
	size_t length = strlen(place);
	while (length > 5 && place[length - 1] == '/')
		place[--length] = '\0';
	return place;
}


/*!	Fills in \a mount's place: the mount point \a target (a vnode, or a
	/proc path), in the mount \a parentID. False when out of memory.
*/
static bool
set_place(ns_mount& mount, const renguin_ns_path& target, int32 parentID)
{
	mount.parent_id = parentID;
	mount.point_name[0] = '\0';
	if (target.in_proc) {
		mount.point = NULL;
		mount.point_proc = proc_place(target.proc_path);
		if (mount.point_proc == NULL)
			return false;
	} else {
		mount.point = target.vnode;
		vfs_acquire_vnode(mount.point);
		node_ref_of(mount.point, &mount.point_device, &mount.point_node);
	}
	mount.path = strdup(target.path != NULL ? target.path : "/");
	return mount.path != NULL;
}


/*!	mount(source, target, MS_BIND [| MS_REC]): do_loopback(). The source is
	a directory or file of this namespace (EINVAL for one under no mount of
	it), the target the same kind of node (ENOTDIR). Without MS_REC a
	source with locked mounts below it is EINVAL (it would show what they
	cover). R3b: the source may be in a /proc mount (a bind of /proc, or of
	a /proc directory), and the target too (a mount point on a /proc path).
*/
static int64
bind_mount(renguin_mntns* ns, uint64 userSource, const renguin_ns_path& target,
	bool recursive)
{
	renguin_ns_path source;
	char* sourcePath = (char*)malloc(B_PATH_NAME_LENGTH);
	if (sourcePath == NULL)
		return -LX_ENOMEM;
	MemoryDeleter sourcePathDeleter(sourcePath);
	if (userSource == 0)
		return -LX_EINVAL;
	ssize_t length = renguin_copy_string_in(sourcePath, userSource,
		B_PATH_NAME_LENGTH);
	if (length < 0)
		return length == B_NAME_TOO_LONG ? -LX_ENAMETOOLONG : -LX_EFAULT;
	if (length == 0)
		return -LX_EINVAL;
	status_t status = renguin_ns_lookup(LX_AT_FDCWD, sourcePath,
		RENGUIN_NS_FOLLOW | RENGUIN_NS_PATH, &source);
	if (status != B_OK)
		return renguin_encode(status);
	struct Putter {
		renguin_ns_path* path;
		~Putter() { renguin_ns_path_put(path); }
	} sourcePutter = { &source };
	if (!source.in_proc && source.vnode == NULL)
		return -LX_EINVAL;

	bool sourceIsDir, targetIsDir;
	if (result_is_dir(source, &sourceIsDir) != B_OK
		|| result_is_dir(target, &targetIsDir) != B_OK) {
		return -LX_ENOENT;
	}

	MutexLocker locker(ns->lock);
	ns_table* table = get_table(ns);
	struct TablePutter {
		ns_table* table;
		~TablePutter() { table_put(table); }
	} tablePutter = { table };

	int32 sourceMount = find_mount(table, source.mount_id);
	int32 targetMount = find_mount(table, target.mount_id);
	if (sourceMount < 0 || targetMount < 0)
		return -LX_EINVAL;		// check_mnt(): not in this namespace
	if (source.in_proc != (table->mounts[sourceMount].type == MOUNT_PROC))
		return -LX_EINVAL;
	if (sourceIsDir != targetIsDir)
		return -LX_ENOTDIR;

	// the mounts below the source: copied with MS_REC; without it, a
	// locked one refuses the bind
	bool* below = (bool*)calloc(table->count + 1, sizeof(bool));
	if (below == NULL)
		return -LX_ENOMEM;
	MemoryDeleter belowDeleter(below);
	int32 belowCount = 0;
	if (sourceIsDir) {
		belowCount = mark_below(table, sourceMount,
			source.in_proc ? NULL : source.vnode,
			source.in_proc ? source.proc_path : NULL, below);
		for (int32 i = 0; i < table->count; i++) {
			if (below[i] && !recursive
				&& (table->mounts[i].flags & MNT_LOCKED) != 0) {
				return -LX_EINVAL;
			}
		}
	}
	if (!recursive)
		belowCount = 0;
	if (table->count + 1 + belowCount > kMaxMounts)
		return -LX_ENOSPC;

	ns_table* fresh = table_copy(table, 1 + belowCount);
	if (fresh == NULL)
		return -LX_ENOMEM;

	// clone_mnt(): the new mount has the source mount's flags (its locks
	// too), but is not locked itself
	const ns_mount& from = table->mounts[sourceMount];
	ns_mount& mount = fresh->mounts[fresh->count];
	memset(&mount, 0, sizeof(mount));
	mount.id = new_mount_id();
	mount.flags = from.flags & ~MNT_LOCKED;
	// R5: never less restricted than the source as it was reached; PR #108
	// review: a flag the source has beyond its mount's is locked as well,
	// so that a remount cannot clear it
	{
		const uint32 added = source.flags & ~mount.flags
			& (RENGUIN_MNT_RDONLY | RENGUIN_MNT_NOSUID | RENGUIN_MNT_NODEV
				| RENGUIN_MNT_NOEXEC);
		mount.flags |= added;
		if ((added & RENGUIN_MNT_RDONLY) != 0)
			mount.flags |= MNT_LOCK_RDONLY;
		if ((added & RENGUIN_MNT_NOSUID) != 0)
			mount.flags |= MNT_LOCK_NOSUID;
		if ((added & RENGUIN_MNT_NODEV) != 0)
			mount.flags |= MNT_LOCK_NODEV;
		if ((added & RENGUIN_MNT_NOEXEC) != 0)
			mount.flags |= MNT_LOCK_NOEXEC;
	}
	fresh->count++;
	if (source.in_proc) {
		mount.type = MOUNT_PROC;
		mount.root_is_dir = sourceIsDir;
		char* place = proc_place(source.proc_path);
		if (place != NULL) {
			// R5: a /sys directory makes a sysfs mount
			size_t topLength;
			mount.sysfs = is_sys_path(place, &topLength);
			mount.fs_root = strdup(strlen(place) > topLength
				? place + topLength : "/");
			free(place);
		}
	} else {
		mount.type = from.type == MOUNT_DEV
			&& same_node(source.vnode, from.root) ? MOUNT_DEV : MOUNT_BIND;
		mount.root = source.vnode;
		vfs_acquire_vnode(mount.root);
		node_ref_of(mount.root, &mount.root_device, &mount.root_node);
		mount.root_is_dir = sourceIsDir;
		mount.instance = renguin_fs_instance_acquire(from.instance);
		mount.fs_root = fs_root_of(source.vnode, sourceIsDir, source.name);
	}
	if (!set_place(mount, target, table->mounts[targetMount].id)
		|| mount.fs_root == NULL) {
		table_put(fresh);
		return -LX_ENOMEM;
	}

	if (recursive && belowCount > 0) {
		status = copy_below(fresh, table, below, sourceMount, mount.id,
			source.path != NULL ? source.path : "/", mount.path);
		if (status != B_OK) {
			table_put(fresh);
			return -LX_ENOMEM;
		}
	}

	status = set_table(ns, fresh);
	if (status != B_OK)
		return renguin_encode(status);
	TRACE("bind %s -> %s\n", sourcePath, mount.path);
	return 0;
}


/*!	mount(NULL, target, MS_REMOUNT | MS_BIND | flags): do_reconfigure_mnt().
	The target must be a mount's root (EINVAL); a locked flag cannot be
	cleared (EPERM). The atime flags stay as they were unless asked for.
*/
static int64
remount_bind(renguin_mntns* ns, const renguin_ns_path& target, uint64 flags)
{
	MutexLocker locker(ns->lock);
	ns_table* table = get_table(ns);
	struct TablePutter {
		ns_table* table;
		~TablePutter() { table_put(table); }
	} tablePutter = { table };
	int32 index = find_mount(table, target.mount_id);
	if (index < 0 || !target.mount_root)
		return -LX_EINVAL;
	uint32 old = table->mounts[index].flags;
	uint32 wanted = mnt_flags_of(flags);
	if ((flags & (LX_MS_NOATIME | LX_MS_NODIRATIME | LX_MS_RELATIME
			| LX_MS_STRICTATIME)) == 0) {
		wanted = (wanted & ~MNT_ATIME_MASK) | (old & MNT_ATIME_MASK);
	}
	if (!can_change_locked_flags(old, wanted))
		return -LX_EPERM;
	ns_table* fresh = table_copy(table, 0);
	if (fresh == NULL)
		return -LX_ENOMEM;
	fresh->mounts[index].flags = (old & ~MNT_USER_SETTABLE)
		| (wanted & MNT_USER_SETTABLE);
	return renguin_encode(set_table(ns, fresh));
}


/*!	R3b: Linux's mount_too_revealing() and mnt_already_visible() for a new
	proc mount in a namespace owned by a user namespace other than the
	first: some proc mount of the namespace must show all of proc (its root
	is proc's root) with no locked mount on anything but an empty
	directory below it (proc has no permanently empty directories in
	Renguin, so: none), and with flags no more permissive than the new
	mount's where they are locked. The new mount inherits those locks
	(\a _flags). True: too revealing (EPERM).
*/
static bool
mount_too_revealing(const ns_table* table, renguin_mntns* ns, uint32* _flags)
{
	if (ns->owner == NULL)
		return false;
	uint32 wanted = *_flags;
	for (int32 i = 0; i < table->count; i++) {
		const ns_mount& mount = table->mounts[i];
		if (mount.type != MOUNT_PROC || mount.sysfs)
			continue;
		if (mount.fs_root != NULL && strcmp(mount.fs_root, "/") != 0)
			continue;
		if ((mount.flags & MNT_LOCK_RDONLY) != 0
			&& (wanted & RENGUIN_MNT_RDONLY) == 0) {
			continue;
		}
		if ((mount.flags & MNT_LOCK_ATIME) != 0
			&& (mount.flags & MNT_ATIME_MASK) != (wanted & MNT_ATIME_MASK)) {
			continue;
		}
		bool covered = false;
		for (int32 j = 0; j < table->count && !covered; j++) {
			const ns_mount& child = table->mounts[j];
			if (child.parent_id == mount.id
				&& (child.flags & MNT_LOCKED) != 0) {
				covered = true;
			}
		}
		if (covered)
			continue;
		*_flags |= mount.flags & (MNT_LOCK_RDONLY | MNT_LOCK_ATIME);
		return false;
	}
	return true;
}


/*!	R3b: do_new_mount() of a tmpfs, proc, devpts or mqueue on \a target (a
	directory: ENOTDIR otherwise). proc is of the team's PID namespace,
	which is the one PID view until R4: **Deviation:** Linux mounts proc
	only for a user namespace that owns the PID namespace (so a user
	namespace needs a PID namespace of its own); Renguin lets any user
	namespace that may mount do it, under mount_too_revealing(), so that it
	shows nothing the namespace does not show already. proc's options
	(hidepid=, gid=, subset=) are EINVAL (rule 2.1).
*/
static int64
new_mount(renguin_mntns* ns, const char* type, const renguin_ns_path& target,
	uint64 flags, const char* data)
{
	int32 kind;
	if (strcmp(type, "tmpfs") == 0)
		kind = RENGUIN_FS_TMPFS;
	else if (strcmp(type, "devpts") == 0)
		kind = RENGUIN_FS_DEVPTS;
	else if (strcmp(type, "mqueue") == 0)
		kind = RENGUIN_FS_MQUEUE;
	else if (strcmp(type, "proc") == 0)
		kind = 0;
	else
		return -LX_ENODEV;

	// the flags a new mount takes (path_mount()); the ones Renguin does not
	// implement are refused (rule 2.1)
	if ((flags & ~(uint64)(LX_MS_RDONLY | LX_MS_NOSUID | LX_MS_NODEV
			| LX_MS_NOEXEC | LX_MS_NOATIME | LX_MS_NODIRATIME
			| LX_MS_RELATIME | LX_MS_STRICTATIME | LX_MS_SILENT)) != 0) {
		return -LX_EINVAL;
	}

	off_t size = 0;
	mode_t mode = 0;
	if (kind == 0) {
		if (data != NULL && data[0] != '\0')
			return -LX_EINVAL;
	} else {
		int64 result = renguin_fs_parse_options(kind, data, &size, &mode);
		if (result != 0)
			return result;
	}
	bool isDir;
	if (result_is_dir(target, &isDir) != B_OK)
		return -LX_ENOENT;
	if (!isDir)
		return -LX_ENOTDIR;

	renguin_fs_instance* instance = NULL;
	if (kind != 0) {
		status_t status = renguin_fs_instance_new(kind, size, mode, &instance);
		if (status != B_OK)
			return status == B_NO_MEMORY ? -LX_ENOMEM : renguin_encode(status);
	}
	struct InstancePutter {
		renguin_fs_instance* instance;
		~InstancePutter() { renguin_fs_instance_put(instance); }
	} instancePutter = { instance };

	MutexLocker locker(ns->lock);
	ns_table* table = get_table(ns);
	struct TablePutter {
		ns_table* table;
		~TablePutter() { table_put(table); }
	} tablePutter = { table };
	int32 targetMount = find_mount(table, target.mount_id);
	if (targetMount < 0)
		return -LX_EINVAL;
	uint32 mountFlags = mnt_flags_of(flags);
	if (kind == 0 && mount_too_revealing(table, ns, &mountFlags))
		return -LX_EPERM;
	if (table->count + 1 > kMaxMounts)
		return -LX_ENOSPC;

	ns_table* fresh = table_copy(table, 1);
	if (fresh == NULL)
		return -LX_ENOMEM;
	ns_mount& mount = fresh->mounts[fresh->count];
	memset(&mount, 0, sizeof(mount));
	fresh->count++;
	mount.id = new_mount_id();
	mount.flags = mountFlags;
	mount.root_is_dir = true;
	if (kind == 0) {
		mount.type = MOUNT_PROC;
		mount.fs_root = strdup("/");
	} else {
		mount.type = MOUNT_BIND;
		mount.instance = renguin_fs_instance_acquire(instance);
		mount.root = renguin_fs_instance_root(instance);
		vfs_acquire_vnode(mount.root);
		node_ref_of(mount.root, &mount.root_device, &mount.root_node);
		mount.fs_root = strdup("/");
	}
	if (!set_place(mount, target, table->mounts[targetMount].id)
		|| mount.fs_root == NULL) {
		table_put(fresh);
		return -LX_ENOMEM;
	}
	status_t status = set_table(ns, fresh);
	if (status != B_OK)
		return renguin_encode(status);
	TRACE("new %s at %s\n", type, mount.path);
	return 0;
}


/*!	R3b: mount(source, target, MS_MOVE): do_move_mount(). The source is a
	mount's root (EINVAL), not locked and not the namespace's root (EINVAL),
	of the same kind as the target (EINVAL), and the target is not in the
	tree it moves (ELOOP). The mounts below it go with it.
*/
static int64
move_mount(renguin_mntns* ns, uint64 userSource, const renguin_ns_path& target)
{
	if (userSource == 0)
		return -LX_EINVAL;
	renguin_ns_path source;
	status_t status = renguin_ns_user_lookup(LX_AT_FDCWD, userSource,
		RENGUIN_NS_FOLLOW | RENGUIN_NS_PATH, &source);
	if (status != B_OK)
		return renguin_encode(status);
	struct Putter {
		renguin_ns_path* path;
		~Putter() { renguin_ns_path_put(path); }
	} sourcePutter = { &source };
	bool sourceIsDir, targetIsDir;
	if (result_is_dir(source, &sourceIsDir) != B_OK
		|| result_is_dir(target, &targetIsDir) != B_OK) {
		return -LX_ENOENT;
	}

	MutexLocker locker(ns->lock);
	ns_table* table = get_table(ns);
	struct TablePutter {
		ns_table* table;
		~TablePutter() { table_put(table); }
	} tablePutter = { table };
	int32 old = find_mount(table, source.mount_id);
	int32 point = find_mount(table, target.mount_id);
	if (old < 0 || point < 0)
		return -LX_EINVAL;
	if ((table->mounts[old].flags & MNT_LOCKED) != 0)
		return -LX_EINVAL;
	if (!source.mount_root)
		return -LX_EINVAL;
	if (table->mounts[old].parent_id < 0)
		return -LX_EINVAL;
	if (sourceIsDir != targetIsDir)
		return -LX_EINVAL;
	for (int32 p = point, steps = 0; p >= 0 && steps <= table->count;
			steps++) {
		if (p == old)
			return -LX_ELOOP;
		if (table->mounts[p].parent_id < 0)
			break;
		p = index_of(table, table->mounts[p].parent_id);
	}

	ns_table* fresh = table_copy(table, 0);
	if (fresh == NULL)
		return -LX_ENOMEM;
	bool* below = (bool*)calloc(table->count + 1, sizeof(bool));
	if (below == NULL) {
		table_put(fresh);
		return -LX_ENOMEM;
	}
	MemoryDeleter belowDeleter(below);
	below[old] = true;
	mark_below(table, old, NULL, NULL, below);
		// the children of the mount (and theirs): every mount whose parent
		// is marked
	ns_mount& moved = fresh->mounts[old];
	const char* fromPath = table->mounts[old].path != NULL
		? table->mounts[old].path : "/";
	if (moved.point != NULL)
		vfs_put_vnode(moved.point);
	moved.point = NULL;
	free(moved.point_proc);
	moved.point_proc = NULL;
	free(moved.path);
	moved.path = NULL;
	if (!set_place(moved, target, table->mounts[point].id)) {
		table_put(fresh);
		return -LX_ENOMEM;
	}
	for (int32 i = 0; i < table->count; i++) {
		if (!below[i] || i == old)
			continue;
		char* path = moved_path(table->mounts[i].path != NULL
			? table->mounts[i].path : "/", fromPath, moved.path);
		if (path == NULL) {
			table_put(fresh);
			return -LX_ENOMEM;
		}
		free(fresh->mounts[i].path);
		fresh->mounts[i].path = path;
	}
	return renguin_encode(set_table(ns, fresh));
}


int64
renguin_sys_mount(uint64 userSource, uint64 userTarget, uint64 userType,
	uint64 flags, uint64 userData)
{
	// discard the magic
	if ((flags & LX_MS_MGC_MSK) == LX_MS_MGC_VAL)
		flags &= ~(uint64)LX_MS_MGC_MSK;
	flags &= 0xffffffff;
	if ((flags & LX_MS_NOUSER) != 0)
		return -LX_EINVAL;

	const bool newMount = (flags & (LX_MS_REMOUNT | LX_MS_BIND | LX_MS_MOVE
		| LX_MS_SHARED | LX_MS_PRIVATE | LX_MS_SLAVE | LX_MS_UNBINDABLE)) == 0;
	char typeBuffer[32];
	typeBuffer[0] = '\0';
	if (newMount && userType != 0) {
		ssize_t length = renguin_copy_string_in(typeBuffer, userType,
			sizeof(typeBuffer));
		if (length < 0 && length != B_NAME_TOO_LONG)
			return -LX_EFAULT;
		if (length == B_NAME_TOO_LONG)
			typeBuffer[0] = '\0';
	}
	char* data = NULL;
	if (newMount && userData != 0) {
		data = (char*)malloc(B_PAGE_SIZE);
		if (data == NULL)
			return -LX_ENOMEM;
		ssize_t length = renguin_copy_string_in(data, userData, B_PAGE_SIZE);
		if (length < 0) {
			free(data);
			return length == B_NAME_TOO_LONG ? -LX_EINVAL : -LX_EFAULT;
		}
	}
	MemoryDeleter dataDeleter(data);

	// the target, following links as Linux does (user_path_at() with
	// LOOKUP_FOLLOW); a new mount, a bind and a move go onto the newest
	// mount there (lock_mount())
	uint32 lookupFlags = RENGUIN_NS_FOLLOW | RENGUIN_NS_PATH;
	if (newMount || (flags & (LX_MS_BIND | LX_MS_MOVE)) != 0) {
		if ((flags & LX_MS_REMOUNT) == 0)
			lookupFlags |= RENGUIN_NS_MOUNTPOINT;
	}
	renguin_ns_path target;
	status_t status = renguin_ns_user_lookup(LX_AT_FDCWD, userTarget,
		lookupFlags, &target);
	if (status != B_OK)
		return renguin_encode(status);
	struct Putter {
		renguin_ns_path* path;
		~Putter() { renguin_ns_path_put(path); }
	} targetPutter = { &target };

	renguin_mntns* ns = current_ns();
	if (!may_mount(ns))
		return -LX_EPERM;
	if (!target.in_proc && target.vnode == NULL)
		return -LX_ENOENT;

	if ((flags & (LX_MS_REMOUNT | LX_MS_BIND)) == (LX_MS_REMOUNT | LX_MS_BIND))
		return remount_bind(ns, target, flags);
	if ((flags & LX_MS_REMOUNT) != 0) {
		// a remount of the file system itself: **Deviation** for a tmpfs
		// the namespace made (Linux lets its owner change size= then);
		// every other super block belongs to the first user namespace
		return -LX_EPERM;
	}
	if ((flags & LX_MS_BIND) != 0)
		return bind_mount(ns, userSource, target, (flags & LX_MS_REC) != 0);
	if ((flags & (LX_MS_SHARED | LX_MS_PRIVATE | LX_MS_SLAVE
			| LX_MS_UNBINDABLE)) != 0) {
		// do_change_type(): the target is a mount's root; one type at a
		// time. Every mount is private already (section 4.3); slave is
		// private too, shared and unbindable are refused.
		uint64 type = flags & (LX_MS_SHARED | LX_MS_PRIVATE | LX_MS_SLAVE
			| LX_MS_UNBINDABLE);
		if ((type & (type - 1)) != 0)
			return -LX_EINVAL;
		if ((flags & ~(uint64)(type | LX_MS_REC | LX_MS_SILENT)) != 0)
			return -LX_EINVAL;
		if (!target.mount_root)
			return -LX_EINVAL;
		if ((type & (LX_MS_SHARED | LX_MS_UNBINDABLE)) != 0)
			return -LX_EINVAL;
		return 0;
	}
	if ((flags & LX_MS_MOVE) != 0)
		return move_mount(ns, userSource, target);
	if (typeBuffer[0] == '\0')
		return userType == 0 ? -LX_EINVAL : -LX_ENODEV;
	return new_mount(ns, typeBuffer, target, flags, data);
}


/*!	umount2(): can_umount() and do_umount() for a mount of the calling
	team's namespace. The path must be a mount's root (EINVAL), a locked
	mount stays (EINVAL), and so does the namespace's root mount (after a
	pivot_root() the old root is not the root any more). Without MNT_DETACH
	a mount with mounts on it is EBUSY; with it, they go too. R3b: the
	path goes onto the newest mount on the place it names, also for "."
	(Linux's LOOKUP_MOUNTPOINT). **Deviation:** Linux also says EBUSY for a
	mount with open files or working directories in it, which Renguin does
	not count; such descriptors keep working, as after MNT_DETACH, and the
	volume of a tmpfs goes when the last of them does.
*/
int64
renguin_sys_umount2(uint64 userTarget, uint64 flags)
{
	if ((flags & ~(uint64)(LX_MNT_FORCE | LX_MNT_DETACH | LX_MNT_EXPIRE
			| LX_UMOUNT_NOFOLLOW)) != 0) {
		return -LX_EINVAL;
	}
	renguin_ns_path target;
	status_t status = renguin_ns_user_lookup(LX_AT_FDCWD, userTarget,
		((flags & LX_UMOUNT_NOFOLLOW) != 0 ? 0 : RENGUIN_NS_FOLLOW)
			| RENGUIN_NS_MOUNTPOINT, &target);
	if (status != B_OK)
		return renguin_encode(status);
	struct Putter {
		renguin_ns_path* path;
		~Putter() { renguin_ns_path_put(path); }
	} targetPutter = { &target };

	renguin_mntns* ns = current_ns();
	if (!may_mount(ns))
		return -LX_EPERM;
	if ((flags & LX_MNT_FORCE) != 0)
		return -LX_EPERM;		// needs CAP_SYS_ADMIN in the first namespace

	MutexLocker locker(ns->lock);
	ns_table* table = get_table(ns);
	struct TablePutter {
		ns_table* table;
		~TablePutter() { table_put(table); }
	} tablePutter = { table };
	int32 index = find_mount(table, target.mount_id);
	if (index < 0)
		return -LX_EINVAL;
	if (!target.mount_root)
		return -LX_EINVAL;
	if ((table->mounts[index].flags & MNT_LOCKED) != 0)
		return -LX_EINVAL;
	if (table->mounts[index].parent_id < 0)
		return -LX_EINVAL;
	if ((flags & LX_MNT_EXPIRE) != 0) {
		if ((flags & LX_MNT_DETACH) != 0)
			return -LX_EINVAL;
		return -LX_EAGAIN;		// the first call only marks it
	}

	bool* gone = (bool*)calloc(table->count + 1, sizeof(bool));
	if (gone == NULL)
		return -LX_ENOMEM;
	MemoryDeleter goneDeleter(gone);
	gone[index] = true;
	bool changed = true;
	bool hasChildren = false;
	while (changed) {
		changed = false;
		for (int32 i = 0; i < table->count; i++) {
			if (gone[i])
				continue;
			int32 parent = index_of(table, table->mounts[i].parent_id);
			if (parent >= 0 && gone[parent]) {
				gone[i] = true;
				changed = true;
				hasChildren = true;
			}
		}
	}
	if (hasChildren && (flags & LX_MNT_DETACH) == 0)
		return -LX_EBUSY;

	ns_table* fresh = table_copy(table, 0, gone);
	if (fresh == NULL)
		return -LX_ENOMEM;
	// the walk's references and this table's go first, so that the last
	// mount of a tmpfs takes its volume down at once, not a second later
	// (the volume is busy while they hold its root)
	renguin_ns_path_put(&target);
	table_put(table);
	tablePutter.table = NULL;
	return renguin_encode(set_table(ns, fresh));
}


// #pragma mark - pivot_root and chroot


/*!	Whether (\a mount, \a vnode) is (\a toMount, \a toVnode) or below it,
	going up through the table (Linux's is_path_reachable()).
*/
static bool
reachable(const ns_table* table, int32 mount, struct vnode* vnode,
	int32 toMount, struct vnode* toVnode)
{
	struct vnode* current = vnode;
	for (int32 steps = 0; mount >= 0 && mount != toMount
			&& steps <= table->count; steps++) {
		const ns_mount& m = table->mounts[mount];
		int32 parent = index_of(table, m.parent_id);
		if (parent < 0 || m.point_proc != NULL)
			return false;
		current = m.point != NULL ? m.point : table->mounts[parent].root;
		mount = parent;
	}
	if (mount != toMount || current == NULL || toVnode == NULL)
		return false;
	return is_below(current, toVnode);
}


/*!	R3b: pivot_root(new_root, put_old), Linux 6.1's: CAP_SYS_ADMIN (EPERM);
	both directories (ENOTDIR); new_root not locked, a mount's root and not
	the root's mount (EINVAL, EBUSY); put_old (onto the newest mount on it)
	not on the root's mount (EBUSY) and at or below new_root (EINVAL); the
	caller's root a mount's root (EINVAL). new_root's mount takes the
	root's place; the root's mount goes to put_old. The root's lock moves
	to new_root's mount, so the old root can be unmounted (bubblewrap's
	umount2(oldroot, MNT_DETACH)). The calling team's root, and its working
	directory where it was the old root, become new_root, and so do those of
	every other team of the namespace (chroot_fs_refs(); security review of
	R3b: before, only the caller's moved).
*/
int64
renguin_sys_pivot_root(uint64 userNewRoot, uint64 userPutOld)
{
	renguin_mntns* ns = current_ns();
	if (!may_mount(ns))
		return -LX_EPERM;
	renguin_ns_path newRoot, putOld;
	status_t status = renguin_ns_user_lookup(LX_AT_FDCWD, userNewRoot,
		RENGUIN_NS_FOLLOW | RENGUIN_NS_PATH, &newRoot);
	if (status != B_OK)
		return renguin_encode(status);
	struct Putter {
		renguin_ns_path* path;
		~Putter() { renguin_ns_path_put(path); }
	} newPutter = { &newRoot };
	bool isDir;
	if (result_is_dir(newRoot, &isDir) != B_OK)
		return -LX_ENOENT;
	if (!isDir)
		return -LX_ENOTDIR;
	status = renguin_ns_user_lookup(LX_AT_FDCWD, userPutOld,
		RENGUIN_NS_FOLLOW | RENGUIN_NS_PATH | RENGUIN_NS_MOUNTPOINT, &putOld);
	if (status != B_OK)
		return renguin_encode(status);
	Putter oldPutter = { &putOld };
	if (result_is_dir(putOld, &isDir) != B_OK)
		return -LX_ENOENT;
	if (!isDir)
		return -LX_ENOTDIR;
	// **Deviation:** a /proc place as either is EINVAL (no target needs it)
	if (newRoot.in_proc || putOld.in_proc)
		return -LX_EINVAL;

	// R3b review: one pivot at a time in a namespace, through the update
	// of its teams (pivot_lock, then lock); the arrays for that update are
	// allocated first, so that ENOMEM leaves everything unchanged
	MutexLocker pivotLocker(ns->pivot_lock);
	pivot_members members;
	if (pivot_members_init(ns, members) != B_OK)
		return -LX_ENOMEM;
	struct MembersFreer {
		pivot_members* members;
		~MembersFreer()
		{
			free(members->teams);
			free(members->released);
		}
	} membersFreer = { &members };
	MutexLocker locker(ns->lock);
	ns_table* table = get_table(ns);
	struct TablePutter {
		ns_table* table;
		~TablePutter() { table_put(table); }
	} tablePutter = { table };
	walk_pos root;
	status = root_pos(table, &root, true);
	if (status != B_OK)
		return renguin_encode(status);
	struct PosPutter {
		walk_pos* pos;
		~PosPutter() { pos_put(*pos); }
	} rootPutter = { &root };

	int32 newMount = find_mount(table, newRoot.mount_id);
	int32 oldMount = find_mount(table, putOld.mount_id);
	int32 rootMount = root.mount;
	if (newMount < 0 || oldMount < 0 || rootMount < 0)
		return -LX_EINVAL;		// check_mnt()
	if ((table->mounts[newMount].flags & MNT_LOCKED) != 0)
		return -LX_EINVAL;
	if (newMount == rootMount || oldMount == rootMount)
		return -LX_EBUSY;
	if (!same_node(root.vnode, table->mounts[rootMount].root))
		return -LX_EINVAL;		// the root is not a mount's root
	if (!newRoot.mount_root)
		return -LX_EINVAL;
	if (!reachable(table, oldMount, putOld.vnode, newMount, newRoot.vnode))
		return -LX_EINVAL;
	if (!reachable(table, newMount, newRoot.vnode, rootMount, root.vnode))
		return -LX_EINVAL;

	ns_table* fresh = table_copy(table, 0);
	if (fresh == NULL)
		return -LX_ENOMEM;
	ns_mount& fromNew = fresh->mounts[newMount];
	ns_mount& fromRoot = fresh->mounts[rootMount];
	const char* newPath = table->mounts[newMount].path != NULL
		? table->mounts[newMount].path : "/";
	char* putOldPath = moved_path(putOld.path != NULL ? putOld.path : "/",
		newPath, "/");
	if (putOldPath == NULL) {
		table_put(fresh);
		return -LX_ENOMEM;
	}
	MemoryDeleter putOldPathDeleter(putOldPath);

	// the paths as the new root sees them: below new_root, cut; anything
	// else, below put_old
	for (int32 i = 0; i < fresh->count; i++) {
		if (i == newMount)
			continue;
		const char* path = table->mounts[i].path != NULL
			? table->mounts[i].path : "/";
		size_t length = strlen(newPath);
		char* moved;
		if (strcmp(newPath, "/") != 0 && strncmp(path, newPath, length) == 0
			&& (path[length] == '/' || path[length] == '\0')) {
			moved = moved_path(path, newPath, "/");
		} else
			moved = moved_path(path, "/", putOldPath);
		if (moved == NULL) {
			table_put(fresh);
			return -LX_ENOMEM;
		}
		free(fresh->mounts[i].path);
		fresh->mounts[i].path = moved;
	}

	// new_root's mount takes the root's place (its parent and mount point)
	struct vnode* newPoint = fromRoot.point;
	if (newPoint != NULL)
		vfs_acquire_vnode(newPoint);
	if (fromNew.point != NULL)
		vfs_put_vnode(fromNew.point);
	fromNew.point = newPoint;
	fromNew.point_device = fromRoot.point_device;
	fromNew.point_node = fromRoot.point_node;
	memcpy(fromNew.point_name, fromRoot.point_name,
		sizeof(fromNew.point_name));
	free(fromNew.point_proc);
	fromNew.point_proc = fromRoot.point_proc != NULL
		? strdup(fromRoot.point_proc) : NULL;
	fromNew.parent_id = fromRoot.parent_id;
	free(fromNew.path);
	fromNew.path = strdup(fromRoot.parent_id < 0 ? "/"
		: table->mounts[rootMount].path);
	if (fromNew.path == NULL) {
		table_put(fresh);
		return -LX_ENOMEM;
	}
	if ((fromRoot.flags & MNT_LOCKED) != 0) {
		fromNew.flags |= MNT_LOCKED;
		fromRoot.flags &= ~MNT_LOCKED;
	}
	// the old root's mount goes to put_old
	if (fromRoot.point != NULL)
		vfs_put_vnode(fromRoot.point);
	fromRoot.point = putOld.vnode;
	vfs_acquire_vnode(fromRoot.point);
	node_ref_of(fromRoot.point, &fromRoot.point_device,
		&fromRoot.point_node);
	fromRoot.point_name[0] = '\0';
	free(fromRoot.point_proc);
	fromRoot.point_proc = NULL;
	fromRoot.parent_id = table->mounts[oldMount].id;
	free(fromRoot.path);
	fromRoot.path = strdup(putOldPath);
	if (fromRoot.path == NULL) {
		table_put(fresh);
		return -LX_ENOMEM;
	}
	const bool rootWasNamespaceRoot = table->mounts[rootMount].parent_id < 0;
	const int32 oldRootID = table->mounts[rootMount].id;
	int32 newID = fromNew.id;
	status = set_table(ns, fresh);
	if (status != B_OK)
		return renguin_encode(status);
	locker.Unlock();

	// chroot_fs_refs(): the namespace's other teams (security review of
	// R3b), then the caller: its root, and its working directory if that
	// was the old root
	members_pivoted(ns, members, root.vnode, oldRootID, rootWasNamespaceRoot,
		newRoot.vnode, newID, newRoot.flags | RENGUIN_MNT_KNOWN);
	if (rootWasNamespaceRoot)
		set_team_root(NULL, -1);
	else
		set_team_root(newRoot.vnode, newID);
	vfs_set_root_vnode(newRoot.vnode);
	struct vnode* cwd;
	uint32 cwdFlags;
	if (renguin_ns_cwd_vnode(&cwd, &cwdFlags) == B_OK) {
		if (same_node(cwd, root.vnode)) {
			// (a kernel descriptor: PR #108 review, third round)
			int fd = vfs_open_vnode_any(newRoot.vnode, O_RDONLY | O_CLOEXEC,
				true);
			if (fd >= 0) {
				renguin_ns_set_cwd(fd, newRoot.flags | RENGUIN_MNT_KNOWN,
					true);
				_kern_close(fd);
			}
		}
		vfs_put_vnode(cwd);
	}
	// R6 (review of PR #109, finding 4): a clone(CLONE_FS) partner takes
	// this over, not an older change still pending in the share (which
	// would put the pre-pivot root back)
	renguin_fs_share_changed();
	return 0;
}


/*!	R3b: chroot() inside a mount namespace (section 4.3, the chroot
	privilege rule): the directory (ENOENT, ENOTDIR; search permission,
	EACCES) becomes the team's root position, by vnode, with the mount it
	was found in; CAP_SYS_CHROOT in the team's user namespace is needed
	(EPERM), as Linux's ksys_chroot(); no_new_privs does not prevent it.
	".." stops there, absolute paths and links start there, /proc/self/root
	is it. A working directory or descriptor outside it stays usable and
	leads out of it, as on Linux, but never out of the namespace's table.
	R6: a /proc directory (it has no vnode) gives an empty root instead
	(renguin_ns_chroot_empty(); section 9).
*/
int64
renguin_ns_chroot(uint64 userPath)
{
	renguin_ns_path found;
	status_t status = renguin_ns_user_lookup(LX_AT_FDCWD, userPath,
		RENGUIN_NS_FOLLOW, &found);
	if (status != B_OK)
		return renguin_encode(status);
	struct Putter {
		renguin_ns_path* path;
		~Putter() { renguin_ns_path_put(path); }
	} putter = { &found };
	renguin_team* data = renguin_current_team();
	if (found.in_proc) {
		// R6: a /proc directory: an empty root (renguin_ns_chroot_empty())
		struct stat procStat;
		int64 result = renguin_proc_stat(found.proc_path, true, &procStat);
		if (result != 0)
			return result;
		if (!S_ISDIR(procStat.st_mode))
			return -LX_ENOTDIR;
		if (data == NULL
			|| !renguin_userns_capable(LX_CAP_SYS_CHROOT, data->userns)) {
			return -LX_EPERM;
		}
		result = renguin_ns_chroot_empty();
		if (result == 0)
			renguin_fs_share_changed();
		return result;
	}
	struct stat st;
	status = vfs_stat_vnode(found.vnode, &st);
	if (status != B_OK)
		return renguin_encode(status);
	if (!S_ISDIR(st.st_mode))
		return -LX_ENOTDIR;
	if (vfs_access_vnode(found.vnode, X_OK) != B_OK)
		return -LX_EACCES;
	if (data == NULL
		|| !renguin_userns_capable(LX_CAP_SYS_CHROOT, data->userns)) {
		return -LX_EPERM;
	}

	// the namespace's root itself: no chroot() root (current_chrooted()
	// compares with it)
	renguin_mntns* ns = current_ns();
	ns_table* table = get_table(ns);
	int32 rootIndex = root_index(table);
	bool isRoot = rootIndex >= 0 && found.mount_id
			== table->mounts[rootIndex].id
		&& same_node(found.vnode, table->mounts[rootIndex].root);
	table_put(table);
	if (isRoot)
		set_team_root(NULL, -1);
	else
		set_team_root(found.vnode, found.mount_id);
	vfs_set_root_vnode(found.vnode);
	renguin_fs_share_changed();
	return 0;
}


bool
renguin_ns_chrooted()
{
	struct vnode* root;
	int32 mountID;
	if (!team_root(&root, &mountID))
		return false;
	vfs_put_vnode(root);
	return true;
}


int64
renguin_ns_rofs_error(uint32 flags)
{
	return (flags & RENGUIN_MNT_NOCREATE) != 0 ? -LX_EPERM : -LX_EROFS;
}


// #pragma mark - unshare, clone, setns


/*!	The calling team (single-threaded) moves into \a ns: membership, its
	data, and Haiku's I/O context root (defence in depth: Haiku's own
	walks of a host path, should one remain, stop at the namespace's root
	directory).
*/
static status_t
enter(renguin_mntns* ns, bool keepRoot)
{
	Thread* thread = thread_get_current_thread();
	// R6 (re-review of PR #109, N1): only a single-threaded team changes
	// its mount namespace. Its other threads would read data->mntns without
	// a lock while set_member() drops the old namespace's last reference
	// (a use-after-free, reproduced as a panic in get_table()), and only
	// the calling thread is marked namespaced below. Checked here so that
	// every caller has it (unshare(), setns() and the CLONE_FS hand-over
	// check it before too, for their own errors).
	{
		renguin_team* data = renguin_current_team();
		if (data == NULL)
			return B_BAD_VALUE;
		MutexLocker locker(data->lock);
		if (!renguin_team_single_threaded_locked(thread->team, data))
			return B_NOT_ALLOWED;
	}
	status_t status = set_member(thread->team->id, ns, -1, keepRoot);
	if (status != B_OK)
		return status;
	renguin_team* data = renguin_current_team();
	renguin_thread* threadData = renguin_current_thread_data(true);
	{
		MutexLocker locker(data->lock);
		data->mntns = ns;
		data->start_generation = 0;
		data->initial_confinement.namespaced = true;
		if (threadData != NULL)
			threadData->confinement.namespaced = true;
	}
	renguin_mntns_entered(data);
	return B_OK;
}


void
renguin_mntns_entered(renguin_team* data)
{
	renguin_mntns* ns = data->mntns;
	if (ns == NULL)
		return;
	// the team's root position (R3b), or the namespace's root
	struct vnode* root;
	int32 rootMount;
	if (team_root(&root, &rootMount)) {
		vfs_set_root_vnode(root);
		vfs_put_vnode(root);
		return;
	}
	ns_table* table = get_table(ns);
	int32 index = root_index(table);
	if (index >= 0 && table->mounts[index].root != NULL
		&& table->mounts[index].root_is_dir) {
		vfs_set_root_vnode(table->mounts[index].root);
	}
	table_put(table);
}


/*!	unshare(CLONE_NEWNS): needs CAP_SYS_ADMIN in the caller's user
	namespace (after a CLONE_NEWUSER of the same call, so a new one's
	creator has it). The caller is single-threaded (checked by
	renguin_sys_unshare(): CLONE_NEWNS implies CLONE_FS).
*/
int64
renguin_mntns_unshare(bool newUserNamespace)
{
	(void)newUserNamespace;
	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return -LX_EINVAL;
	if (!renguin_userns_capable(LX_CAP_SYS_ADMIN, data->userns))
		return -LX_EPERM;
	// R6: the caller's file system information is its own from here on
	// (Linux's unshare(CLONE_NEWNS) implies CLONE_FS; fsshare.cpp)
	renguin_fs_share_leave(data);
	if (data->root[0] != '\0' && current_ns() == NULL) {
		// a chroot() root in the first table: its view is copied (the root
		// mount is the chroot() directory), as Linux copies the tree with
		// the process's root in it
	}
	renguin_mntns* ns;
	status_t status = copy_namespace(data->userns, &ns);
	if (status != B_OK)
		return status == ENOSPC ? -LX_ENOSPC : -LX_ENOMEM;
	// the root position is kept, in the copy (Linux's copy_mnt_ns())
	status = enter(ns, true);
	renguin_mntns_put(ns);
	if (status != B_OK)
		return -LX_ENOMEM;
	// the chroot() string root is the root mount now
	MutexLocker locker(data->lock);
	data->root[0] = '\0';
	return 0;
}


status_t
renguin_mntns_create_for_clone(renguin_userns* owner, renguin_mntns** _ns)
{
	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return -LX_EINVAL;
	// copy_namespaces(): CAP_SYS_ADMIN in the child's user namespace (a
	// new one's creator holds it)
	if (owner == data->userns
		&& !renguin_userns_capable(LX_CAP_SYS_ADMIN, owner)) {
		return -LX_EPERM;
	}
	status_t status = copy_namespace(owner, _ns);
	if (status != B_OK)
		return status == ENOSPC ? -LX_ENOSPC : -LX_ENOMEM;
	return 0;
}


status_t
renguin_mntns_join(renguin_mntns* ns)
{
	// setns(): the root and the working directory become the namespace's
	// root (Linux's mntns_install()). R6: Linux refuses a caller sharing
	// its fs_struct (EINVAL); here it leaves the share (fsshare.cpp)
	renguin_fs_share_leave(renguin_current_team());
	status_t status = enter(ns, false);
	if (status != B_OK)
		return status;
	ns_table* table = get_table(ns);
	int32 index = root_index(table);
	if (index >= 0 && table->mounts[index].root != NULL
		&& table->mounts[index].root_is_dir) {
		// (a kernel descriptor: PR #108 review, third round)
		int fd = vfs_open_vnode_any(table->mounts[index].root, O_RDONLY,
			true);
		if (fd >= 0) {
			renguin_ns_set_cwd(fd, mount_file_flags(table->mounts[index])
				| RENGUIN_MNT_KNOWN, true);
			_kern_close(fd);
		}
	}
	table_put(table);
	return B_OK;
}


/*!	R6 (batch 17): chroot() to a /proc directory, which Chromium's
	sandbox does (sandbox/linux/services/credentials.cc,
	ChrootToSafeEmptyDir(): a short-lived clone(CLONE_FS) child chroot()s
	to its own /proc/self/fdinfo/ and ends, which leaves its parent's root
	in a directory that is empty and stays empty). /proc directories have
	no vnode to be a root position (section 4.3), so the calling team gets
	what that root comes to once the child is gone: an empty directory in
	which nothing can be made. The team moves into a new mount namespace
	whose table is one read-only mount (nosuid, nodev, noexec, locked) of
	an empty mqueue instance (mountfs.cpp: no names can be made in it,
	EPERM), owned by the owner of the namespace it was in (the first: the
	first user namespace), so a namespace's CAP_SYS_ADMIN of the caller
	gives no mount() in it, as Linux's chroot() leaves the mount namespace
	as it was. Nothing of the old table is reachable from the new root;
	the working directory stays where it was (Linux's chroot() does not
	move it; Chromium's child chdir("/")s next).
	**Deviations** (section 7): the root is that empty directory at once,
	not the live fdinfo directory of the child while it runs; the team's
	/proc/<pid>/ns/mnt names a namespace of its own.
	The caller has checked CAP_SYS_CHROOT and that the path is a /proc
	directory.
*/
int64
renguin_ns_chroot_empty()
{
	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return -LX_EPERM;
	// re-review of PR #109, N1: the move into a namespace of its own needs
	// a single-threaded team (enter()); refused before anything is made.
	// **Deviation:** Linux chroot()s a multi-threaded process (its threads
	// share the fs_struct); here that is EINVAL (section 7)
	{
		MutexLocker locker(data->lock);
		if (!renguin_team_single_threaded_locked(
				thread_get_current_thread()->team, data)) {
			return -LX_EINVAL;
		}
	}
	renguin_mntns* oldNamespace = current_ns();
	renguin_userns* owner = oldNamespace != NULL ? oldNamespace->owner : NULL;

	renguin_fs_instance* instance;
	status_t status = renguin_fs_instance_new(RENGUIN_FS_MQUEUE, 0, 0555,
		&instance);
	if (status != B_OK)
		return status == B_NO_MEMORY ? -LX_ENOMEM : renguin_encode(status);
	struct InstancePutter {
		renguin_fs_instance* instance;
		~InstancePutter() { renguin_fs_instance_put(instance); }
	} instancePutter = { instance };

	ns_table* table = table_new(1);
	if (table == NULL)
		return -LX_ENOMEM;
	ns_mount& mount = table->mounts[0];
	memset(&mount, 0, sizeof(mount));
	table->count = 1;
	mount.id = new_mount_id();
	mount.parent_id = -1;
	mount.type = MOUNT_BIND;
	mount.flags = RENGUIN_MNT_RDONLY | RENGUIN_MNT_NOSUID | RENGUIN_MNT_NODEV
		| RENGUIN_MNT_NOEXEC | MNT_RELATIME;
	mount.instance = renguin_fs_instance_acquire(instance);
	mount.root = renguin_fs_instance_root(instance);
	vfs_acquire_vnode(mount.root);
	node_ref_of(mount.root, &mount.root_device, &mount.root_node);
	mount.root_is_dir = true;
	mount.path = strdup("/");
	mount.fs_root = strdup("/");
	if (mount.path == NULL || mount.fs_root == NULL) {
		table_put(table);
		return -LX_ENOMEM;
	}
	// locked as a copy for a less privileged owner would be: it cannot be
	// unmounted, moved or made writable
	lock_table(table);

	renguin_mntns* ns;
	status = mntns_new(owner, table, &ns);
	if (status != B_OK) {
		table_put(table);
		return status == ENOSPC ? -LX_ENOSPC : -LX_ENOMEM;
	}
	status = enter(ns, false);
	renguin_mntns_put(ns);
	if (status == B_NOT_ALLOWED)
		return -LX_EINVAL;		// a thread appeared meanwhile: cannot be
	if (status != B_OK)
		return -LX_ENOMEM;
	// a first-table chroot() string root is replaced by this one
	MutexLocker locker(data->lock);
	data->root[0] = '\0';
	return 0;
}


/*!	R6: what clone(CLONE_FS) shares (fsshare.cpp): the calling team's mount
	namespace, its root position in it and the flags its working directory
	was entered with, with references (NULL: the first table; no root
	position).
*/
void
renguin_mntns_fs_snapshot(renguin_mntns** _ns, struct vnode** _root,
	int32* _rootMount, uint32* _cwdFlags)
{
	*_ns = mntns_acquire(current_ns());
	*_root = NULL;
	*_rootMount = -1;
	*_cwdFlags = 0;
	team_id team = thread_get_current_thread()->team->id;
	MutexLocker locker(sMembersLock);
	mntns_member* member = member_locked(team);
	if (member == NULL)
		return;
	if (member->root_vnode != NULL) {
		*_root = member->root_vnode;
		vfs_acquire_vnode(*_root);
		*_rootMount = member->root_mount;
	}
	*_cwdFlags = member->cwd_flags;
}


/*!	R6: the calling team takes over a snapshot of another team sharing its
	file system information (clone(CLONE_FS), fsshare.cpp): the namespace
	(moving into it when it is another), the root position, and the
	working directory \a cwd (a vnode; NULL: kept), set by vnode (a
	directory of mode 0111 cannot be opened; no descriptor slot is used).
	Review of PR #109, finding 1: a team moves into another namespace only
	while single-threaded, as unshare() and setns() require: its other
	threads read data->mntns without a lock, and the old namespace's last
	reference goes with the move (a use-after-free, reproduced as a panic).
	A multi-threaded team gets B_NOT_ALLOWED, and the caller ends it (fail
	closed). Nothing has changed then.
*/
status_t
renguin_mntns_fs_adopt(renguin_mntns* ns, struct vnode* root,
	int32 rootMount, struct vnode* cwd, uint32 cwdFlags)
{
	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return B_BAD_VALUE;
	if (ns != NULL && ns != current_ns()) {
		{
			Thread* thread = thread_get_current_thread();
			MutexLocker locker(data->lock);
			if (!renguin_team_single_threaded_locked(thread->team, data))
				return B_NOT_ALLOWED;
		}
		status_t status = enter(ns, false);
		if (status != B_OK)
			return status;
	}
	if (ns != NULL) {
		set_team_root(root, rootMount);
		renguin_mntns_entered(data);
	}
	if (cwd == NULL)
		return B_OK;
	team_id team = thread_get_current_thread()->team->id;
	MutexLocker locker(data->lock);
	status_t status = vfs_set_cwd_vnode(cwd);
	if (status != B_OK || ns == NULL)
		return status;
	// the mount it was entered through goes with it (renguin_ns_set_cwd())
	dev_t device;
	ino_t node;
	node_ref_of(cwd, &device, &node);
	MutexLocker membersLocker(sMembersLock);
	mntns_member* member = member_locked(team);
	if (member != NULL) {
		member->cwd_device = device;
		member->cwd_node = node;
		member->cwd_flags = cwdFlags;
	}
	return B_OK;
}


// #pragma mark - /proc/<pid>/mounts and mountinfo


static void
escape_into(const char* in, char* out, size_t size)
{
	// spaces, tabs, newlines and backslashes as octal (Linux's mangle())
	size_t used = 0;
	for (; *in != '\0' && used + 5 < size; in++) {
		if (*in == ' ' || *in == '\t' || *in == '\n' || *in == '\\') {
			used += snprintf(out + used, size - used, "\\%03o",
				(unsigned char)*in);
		} else
			out[used++] = *in;
	}
	out[used] = '\0';
}


static void
options_of(uint32 flags, char* out, size_t size)
{
	snprintf(out, size, "%s%s%s%s%s%s%s",
		(flags & RENGUIN_MNT_RDONLY) != 0 ? "ro" : "rw",
		(flags & RENGUIN_MNT_NOSUID) != 0 ? ",nosuid" : "",
		(flags & RENGUIN_MNT_NODEV) != 0 ? ",nodev" : "",
		(flags & RENGUIN_MNT_NOEXEC) != 0 ? ",noexec" : "",
		(flags & MNT_NOATIME) != 0 ? ",noatime" : "",
		(flags & MNT_NODIRATIME) != 0 ? ",nodiratime" : "",
		(flags & MNT_RELATIME) != 0 ? ",relatime" : "");
}


static const char*
linux_fs_name(const char* haikuName)
{
	if (strcmp(haikuName, "devfs") == 0)
		return "devtmpfs";
	if (strcmp(haikuName, "ramfs") == 0)
		return "tmpfs";
	return haikuName;
}


/*!	show_mountinfo() and show_vfsmnt() for the team \a pid's namespace,
	into \a buffer: every mount of the table, in the order they were made,
	the paths as the namespace sees them.
*/
bool
renguin_mntns_generate(team_id pid, char* buffer, size_t size, size_t* _used,
	bool mountinfo)
{
	renguin_mntns* ns = renguin_mntns_acquire_of(pid);
	if (ns == NULL)
		return false;
	ns_table* table = get_table(ns);
	renguin_mntns_put(ns);

	char* point = (char*)malloc(B_PATH_NAME_LENGTH * 4 + 256);
	fs_info* info = (fs_info*)malloc(sizeof(fs_info));
	size_t used = 0;
	if (point != NULL && info != NULL) {
		char* root = point + B_PATH_NAME_LENGTH * 2;
		char* source = root + B_PATH_NAME_LENGTH;
		char* options = source + B_PATH_NAME_LENGTH;
		for (int32 i = 0; i < table->count; i++) {
			const ns_mount& mount = table->mounts[i];
			escape_into(mount.path != NULL ? mount.path : "/", point,
				B_PATH_NAME_LENGTH * 2);
			options_of(mount.flags, options, 256);
			const char* fsType;
			const char* fsSource;
			dev_t device = mount.root_device;
			bool fsReadOnly = false;
			int32 kind = mount_kind(mount);
			if (mount.type == MOUNT_PROC) {
				// R5: /sys shows as Linux's sysfs
				fsType = mount.sysfs ? "sysfs" : "proc";
				fsSource = fsType;
				device = renguin_proc_super_magic();
				escape_into(mount.fs_root != NULL ? mount.fs_root : "/", root,
					B_PATH_NAME_LENGTH);
			} else if (kind > 0) {
				// R3b: Renguin's tmpfs, devpts and mqueue
				fsType = kind == RENGUIN_FS_DEVPTS ? "devpts"
					: kind == RENGUIN_FS_MQUEUE ? "mqueue" : "tmpfs";
				fsSource = fsType;
				escape_into(mount.fs_root != NULL ? mount.fs_root : "/", root,
					B_PATH_NAME_LENGTH);
			} else {
				if (_kern_read_fs_info(mount.root_device, info) != B_OK) {
					strcpy(info->fsh_name, "unknown");
					info->device_name[0] = '\0';
					info->flags = 0;
				}
				fsType = mount.type == MOUNT_DEV ? "devtmpfs"
					: linux_fs_name(info->fsh_name);
				fsSource = info->device_name[0] != '\0' ? info->device_name
					: mount.type == MOUNT_DEV ? "udev" : fsType;
				fsReadOnly = (info->flags & B_FS_IS_READONLY) != 0;
				escape_into(mount.fs_root != NULL ? mount.fs_root : "/", root,
					B_PATH_NAME_LENGTH);
			}
			escape_into(fsSource, source, B_PATH_NAME_LENGTH);
			int written;
			if (mountinfo) {
				int32 parent = mount.parent_id >= 0 ? mount.parent_id
					: mount.id;
				written = snprintf(buffer + used,
					used < size ? size - used : 0,
					"%" B_PRId32 " %" B_PRId32 " 0:%" B_PRIdDEV " %s %s %s - "
					"%s %s %s\n", mount.id, parent, device, root, point,
					options, fsType, source, fsReadOnly ? "ro" : "rw");
			} else {
				written = snprintf(buffer + used,
					used < size ? size - used : 0, "%s %s %s %s 0 0\n",
					source, point, fsType, options);
			}
			if (written > 0)
				used += written;
		}
	}
	free(point);
	free(info);
	table_put(table);
	*_used = used;
	return true;
}


bool
renguin_ns_mount_flags_of(int fd, uint64* _statfsFlags)
{
	uint32 flags = renguin_fd_mount_flags(fd);
	uint64 result = 0x20;	// ST_VALID
	if ((flags & RENGUIN_MNT_RDONLY) != 0)
		result |= LX_ST_RDONLY;
	if ((flags & RENGUIN_MNT_NOSUID) != 0)
		result |= LX_ST_NOSUID;
	if ((flags & RENGUIN_MNT_NODEV) != 0)
		result |= LX_ST_NODEV;
	if ((flags & RENGUIN_MNT_NOEXEC) != 0)
		result |= LX_ST_NOEXEC;
	*_statfsFlags = result | LX_ST_RELATIME;
	return true;
}


// #pragma mark - exec and sockets


/*!	execve() inside a namespace: the program (or a "#!" interpreter) found
	by the walk, with the mount's flags (noexec: EACCES, as Linux's
	path_noexec(); nosuid: the set-id bits are ignored at the load).
*/
status_t
renguin_ns_exec_resolve(const char* path, struct vnode** _vnode,
	uint32* _mountFlags, char* nsPath, size_t nsPathSize)
{
	return renguin_ns_exec_resolve_in(current_ns(), path, _vnode,
		_mountFlags, nsPath, nsPathSize);
}


status_t
renguin_ns_exec_resolve_in(renguin_mntns* ns, const char* path,
	struct vnode** _vnode, uint32* _mountFlags, char* nsPath,
	size_t nsPathSize)
{
	renguin_ns_path found;
	status_t status = lookup_in(ns, LX_AT_FDCWD, path,
		RENGUIN_NS_FOLLOW | (nsPath != NULL ? RENGUIN_NS_PATH : 0), &found);
	if (status != B_OK)
		return status;
	if (found.in_proc) {
		renguin_ns_path_put(&found);
		return B_ENTRY_NOT_FOUND;
	}
	if ((found.flags & RENGUIN_MNT_NOEXEC) != 0) {
		renguin_ns_path_put(&found);
		return B_PERMISSION_DENIED;
	}
	// step 2c review: only a regular file is a program or an interpreter
	// (Linux's open_exec(): EACCES), never a device the walk would hand to
	// the loader without the allowlist of renguin_ns_open()
	struct stat st;
	status = vfs_stat_vnode(found.vnode, &st);
	if (status != B_OK || !S_ISREG(st.st_mode)) {
		renguin_ns_path_put(&found);
		return status != B_OK ? status : B_PERMISSION_DENIED;
	}
	*_vnode = found.vnode;
	*_mountFlags = found.flags;
	if (nsPath != NULL) {
		// the program's absolute path in the namespace, links resolved:
		// what /proc/self/exe and AT_EXECFN say (glibc's static start
		// asserts that it is absolute)
		strlcpy(nsPath, found.path != NULL ? found.path : path, nsPathSize);
	}
	found.vnode = NULL;
	renguin_ns_path_put(&found);
	return B_OK;
}


int
renguin_open_executable(Team* team, const char* path)
{
	(void)path;
	struct vnode* program = renguin_exec_program(team->id);
	if (program == NULL)
		return B_NOT_SUPPORTED;
	int fd = vfs_open_vnode_any(program, O_RDONLY | O_CLOEXEC, true);
	vfs_put_vnode(program);
	return fd;
}


/*!	An AF_UNIX path name inside a namespace (security model section 4.4:
	path names follow the mount table): the walk, then the socket node
	made in, or found by, it. The first table keeps Haiku's own lookup of
	the path net.cpp translated.
*/
status_t
renguin_socket_node(const char* path, bool create, mode_t mode,
	struct vnode** _vnode)
{
	if (!renguin_ns_active())
		return B_NOT_SUPPORTED;
	renguin_ns_path found;
	status_t status = renguin_ns_lookup(LX_AT_FDCWD, path,
		create ? RENGUIN_NS_PARENT : RENGUIN_NS_FOLLOW, &found);
	if (status != B_OK)
		return status;
	struct Putter {
		renguin_ns_path* path;
		~Putter() { renguin_ns_path_put(path); }
	} putter = { &found };
	if (found.in_proc)
		return create ? B_PERMISSION_DENIED : B_ENTRY_NOT_FOUND;
	if (create) {
		if (found.leaf_special || found.dir == NULL)
			return EADDRINUSE;
		if (found.vnode != NULL)
			return EADDRINUSE;
		if ((found.dir_flags & RENGUIN_MNT_RDONLY) != 0)
			return EROFS;
		return vfs_create_special_node_at(found.dir, found.name, NULL,
			S_IFSOCK | (mode & 07777 & ~renguin_current_umask()), 0, NULL,
			_vnode);
	}
	if (found.vnode == NULL)
		return B_ENTRY_NOT_FOUND;
	*_vnode = found.vnode;
	found.vnode = NULL;
	return B_OK;
}
