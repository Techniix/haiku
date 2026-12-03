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
	the parent's root directory.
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
	struct vnode*	point;			// NULL: named, or the root mount
	dev_t			point_device;
	ino_t			point_node;
	char			point_name[8];	// "boot", "dev", "proc" (first_table())
	char*			path;			// where it was mounted (mountinfo)
	char*			fs_root;		// its root inside its volume (mountinfo)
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
	mount.root = mount.point = NULL;
	mount.path = mount.fs_root = NULL;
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
	if (to.path == NULL || to.fs_root == NULL) {
		free(to.path);
		free(to.fs_root);
		to.path = to.fs_root = NULL;
		to.root = to.point = NULL;
		return false;
	}
	if (to.root != NULL)
		vfs_acquire_vnode(to.root);
	if (to.point != NULL)
		vfs_acquire_vnode(to.point);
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
set_member(team_id team, renguin_mntns* ns, team_id cwdFrom = -1)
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
		}
		if (fresh != NULL) {
			fresh->next = sMembers;
			sMembers = fresh;
		}
	}
	if (old != NULL) {
		renguin_mntns_put(old->ns);
		free(old);
	}
	return B_OK;
}


status_t
renguin_mntns_forked(team_id child, renguin_mntns* ns)
{
	// called by the forking team: the child's working directory is its
	return set_member(child, ns, thread_get_current_thread()->team->id);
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
renguin_ns_set_cwd(int fd, uint32 mountFlags)
{
	renguin_team* data = renguin_current_team();
	team_id team = thread_get_current_thread()->team->id;
	MutexLocker locker(data != NULL ? &data->lock : NULL);
	status_t status = _user_setcwd(fd, NULL);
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

	ns_table* table = table_new(4);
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
			| RENGUIN_MNT_NOEXEC | MNT_RELATIME }
	};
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
		} else
			mount.fs_root = strdup("/");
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
	uint32			flags;
	int				links;
	bool			confined;	// a namespace's table (not the first's view)
};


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


/*!	The mount flags a position has: its mount's, with those of the
	descriptor the walk started at while it is in that mount. Under no
	mount of a namespace's table: read-only, nosuid, nodev and noexec
	(fail closed; security review of R3a).
*/
static uint32
pos_flags(const walk_context& context, const walk_pos& pos)
{
	uint32 flags = pos.extra;
	if (pos.mount >= 0)
		flags |= public_flags(context.table->mounts[pos.mount].flags);
	else if (context.confined)
		flags |= UNDER_NO_MOUNT_FLAGS;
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


/*!	"..": Linux's follow_dotdot() against the table. \a pos is the current
	directory (never in /proc: the caller handles that).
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
	char* procPath = buffers->proc;
		// the caller's: "" or a /proc directory the walk starts in
	bool inPts = false;
	bool trailingSlash = false;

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
			strlcpy(procPath, (flags & RENGUIN_NS_IN_ROOT) != 0
				&& context.start_proc[0] != '\0' ? context.start_proc : "/proc",
				sizeof(buffers->proc));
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
			if (dotdot && strcmp(procPath, "/proc") == 0) {
				const ns_mount& mount = context.table->mounts[pos.mount];
				int32 parent = index_of(context.table, mount.parent_id);
				if (parent < 0 || same_pos(pos, context.root)) {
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
					if (status != B_OK)
						break;
				}
				status = check_beneath(context, pos);
				if (status != B_OK)
					break;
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
			if (status == B_OK)
				status = check_beneath(context, pos);
			if (status != B_OK)
				break;
			pos_put(dir);
			path_pop(nsPath);
			if (pos.vnode == NULL)
				strcpy(procPath, "/proc");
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
			status = cross_mounts(context, next);
			if (status != B_OK) {
				pos_put(next);
				break;
			}
			pos_put(dir);
			pos_put(pos);
			pos = next;
			path_push(nsPath, name);
			if (pos.vnode == NULL)
				strcpy(procPath, "/proc");
			inPts = false;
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
					strlcpy(procPath, (flags & RENGUIN_NS_IN_ROOT) != 0
						&& context.start_proc[0] != '\0' ? context.start_proc
						: "/proc", sizeof(buffers->proc));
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
		status = cross_mounts(context, pos);
		if (status != B_OK)
			break;
		if (pos.mount != next.mount || !same_node(pos.vnode, next.vnode)) {
			// a mount root: no entry name
			pos_put(dir);
			result->name[0] = '\0';
			inPts = false;
		}
		path_push(nsPath, name);
		if (pos.vnode == NULL)
			strcpy(procPath, "/proc");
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
	free(result->path);
	init_result(result);
}


//! The calling team's namespace root as a position, with a reference.
static status_t
root_pos(ns_table* table, walk_pos* _pos)
{
	// R3a: the root mount is the table's first, and the team's root is its
	// root (chroot() and pivot_root() inside a namespace come with R3b)
	if (table->count == 0)
		return B_ENTRY_NOT_FOUND;
	_pos->mount = 0;
	_pos->vnode = table->mounts[0].root;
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
	uint32* _flags, int32* _index)
{
	struct vnode* object;
	uint32 flags;
	bool exact;
	status_t status = renguin_proc_link_vnode(procPath, &object, &flags,
		&exact);
	if (status != B_OK)
		return status;
	int32 index = -1;
	struct stat st;
	if (node_stat(object, &st) == B_OK && S_ISDIR(st.st_mode))
		index = containing_mount(table, object);
	if (!exact) {
		flags |= index >= 0 ? public_flags(table->mounts[index].flags)
			: UNDER_NO_MOUNT_FLAGS;
	}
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
	renguin_ns_path* result)
{
	const bool follow = (flags & RENGUIN_NS_FOLLOW) != 0;
	bool plain, magic;
	proc_links(result->proc_path, follow, &plain, &magic);
	if ((flags & RENGUIN_NS_NO_SYMLINKS) != 0 && (plain || magic))
		return B_LINK_LIMIT;
	if ((flags & RENGUIN_NS_NO_MAGICLINKS) != 0 && magic)
		return B_LINK_LIMIT;
	if (ns == NULL || !follow)
		return B_OK;

	struct vnode* object;
	uint32 objectFlags;
	int32 index;
	status_t status = proc_object(table, result->proc_path, &object,
		&objectFlags, &index);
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
		&index);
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
	status_t status = root_pos(table, &context.root);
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
		int32 procMount = -1;
		for (int32 i = table->count - 1; i >= 0 && procMount < 0; i--) {
			if (table->mounts[i].type == MOUNT_PROC)
				procMount = i;
		}
		if (procMount < 0) {
			pos_put(context.root);
			return B_ENTRY_NOT_FOUND;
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
		if (status == B_OK && result->in_proc)
			status = proc_result(ns, table, flags, result);
		if (status != B_OK)
			renguin_ns_path_put(result);
		return status;
	}
	uint32 startFlags = 0;
	if (path[0] != '/' || (flags & RENGUIN_NS_IN_ROOT) != 0) {
		if (dirfd == LX_AT_FDCWD)
			status = renguin_ns_cwd_vnode(&startVnode, &startFlags);
		else {
			status = vfs_get_vnode_from_fd(dirfd, false, &startVnode);
			if (status == B_FILE_ERROR || status == B_BAD_VALUE)
				status = EBADF;
			if (status == B_OK)
				startFlags = renguin_fd_mount_flags(dirfd);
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
	if (status == B_OK && result->in_proc)
		status = proc_result(ns, table, flags, result);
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


uint32
renguin_fd_mount_flags(int fd)
{
	file_descriptor* descriptor = get_fd(get_current_io_context(false), fd);
	if (descriptor == NULL)
		return 0;
	int32 mode = descriptor->open_mode;
	put_fd(descriptor);
	uint32 flags = 0;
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


//! Marks the calling team's descriptor \a fd with the mount's flags.
void
renguin_mark_fd(int fd, uint32 mountFlags)
{
	int32 bits = 0;
	if ((mountFlags & RENGUIN_MNT_RDONLY) != 0)
		bits |= RENGUIN_FD_MNT_RDONLY;
	if ((mountFlags & RENGUIN_MNT_NOEXEC) != 0)
		bits |= RENGUIN_FD_MNT_NOEXEC;
	if ((mountFlags & RENGUIN_MNT_NOSUID) != 0)
		bits |= RENGUIN_FD_MNT_NOSUID;
	if ((mountFlags & RENGUIN_MNT_NODEV) != 0)
		bits |= RENGUIN_FD_MNT_NODEV;
	if (bits == 0)
		return;
	file_descriptor* descriptor = get_fd(get_current_io_context(false), fd);
	if (descriptor == NULL)
		return;
	atomic_or(&descriptor->open_mode, bits);
	put_fd(descriptor);
}


// #pragma mark - paths of vnodes


/*!	The namespace path of the directory \a vnode: its mount's path and the
	host path below the mount's root. "(unreachable)" and the host path
	for one under no mount, as Linux's getcwd() says for a directory
	outside the root.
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
	const char* mountPath = mount.path != NULL ? mount.path : "/";
	if (below[0] == '\0')
		strlcpy(buffer, mountPath, size);
	else if (strcmp(mountPath, "/") == 0)
		strlcpy(buffer, below, size);
	else
		snprintf(buffer, size, "%s%s", mountPath, below);
	return B_OK;
}


status_t
renguin_ns_root_vnode(struct vnode** _vnode)
{
	renguin_mntns* ns = current_ns();
	if (ns == NULL)
		return B_ENTRY_NOT_FOUND;
	ns_table* table = get_table(ns);
	status_t status = B_ENTRY_NOT_FOUND;
	if (table->count > 0 && table->mounts[0].root != NULL) {
		*_vnode = table->mounts[0].root;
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
	devices (EACCES). The descriptor keeps the mount's flags (renguin_mark_fd()).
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
				return -LX_EROFS;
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
			int fd = renguin_install_kernel_fd(kernelFD, closeOnExec);
			if (fd >= 0)
				renguin_mark_fd(fd, found.dir_flags);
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

		int haikuFlags = open_flags_to_haiku(flags)
			& ~(O_CREAT | O_EXCL | O_NOFOLLOW | O_DIRECTORY);
		if (pathOnly)
			haikuFlags = O_RDONLY | (closeOnExec ? O_CLOEXEC : 0);
		if (pathOnly && S_ISLNK(st.st_mode)) {
			// O_PATH | O_NOFOLLOW of a link: Haiku cannot open a link;
			// its directory stands in, as before (path.cpp's first table)
			return -LX_ELOOP;
		}
		int fd = vfs_open_vnode_any(found.vnode, haikuFlags, false);
		if (fd < 0)
			return renguin_encode(fd);
		renguin_mark_fd(fd, found.flags);
		return fd;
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


/*!	Whether \a child's mount point is (\a vnode, in mount \a parent) or
	below it: is_subdir() of copy_tree() and has_locked_children().
*/
static bool
mounted_below(const ns_table* table, const ns_mount& child, int32 parent,
	struct vnode* vnode)
{
	if (child.parent_id != table->mounts[parent].id)
		return false;
	if (child.point == NULL) {
		// named in the parent's root directory
		return same_node(vnode, table->mounts[parent].root);
	}
	return is_below(child.point, vnode);
}


/*!	mount(source, target, MS_BIND [| MS_REC]): do_loopback(). The source is
	a directory or file of this namespace (EINVAL for one under no mount of
	it), the target the same kind of node (ENOTDIR). Without MS_REC a
	source with locked mounts below it is EINVAL (it would show what they
	cover).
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
		RENGUIN_NS_FOLLOW, &source);
	if (status != B_OK)
		return renguin_encode(status);
	struct Putter {
		renguin_ns_path* path;
		~Putter() { renguin_ns_path_put(path); }
	} sourcePutter = { &source };
	if (source.in_proc || source.vnode == NULL)
		return -LX_EINVAL;		// /proc binds come with R3b's proc mounts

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
	if (table->mounts[sourceMount].type == MOUNT_PROC)
		return -LX_EINVAL;

	struct stat sourceStat, targetStat;
	if (vfs_stat_vnode(source.vnode, &sourceStat) != B_OK
		|| vfs_stat_vnode(target.vnode, &targetStat) != B_OK) {
		return -LX_ENOENT;
	}
	if (S_ISDIR(sourceStat.st_mode) != S_ISDIR(targetStat.st_mode))
		return -LX_ENOTDIR;

	// the mounts below the source: copied with MS_REC; without it, a
	// locked one refuses the bind
	bool* below = (bool*)calloc(table->count + 1, sizeof(bool));
	if (below == NULL)
		return -LX_ENOMEM;
	MemoryDeleter belowDeleter(below);
	int32 belowCount = 0;
	if (S_ISDIR(sourceStat.st_mode)) {
		// walk the tree below sourceMount: children first found by
		// position, their children by parent
		for (int32 i = 0; i < table->count; i++) {
			if (i != sourceMount && mounted_below(table, table->mounts[i],
					sourceMount, source.vnode)) {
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
		for (int32 i = 0; i < table->count; i++) {
			if (!below[i])
				continue;
			belowCount++;
			if (!recursive && (table->mounts[i].flags & MNT_LOCKED) != 0)
				return -LX_EINVAL;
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
	ns_mount& mount = fresh->mounts[fresh->count];
	memset(&mount, 0, sizeof(mount));
	mount.id = new_mount_id();
	mount.parent_id = table->mounts[targetMount].id;
	mount.type = table->mounts[sourceMount].type == MOUNT_DEV
		&& same_node(source.vnode, table->mounts[sourceMount].root)
		? MOUNT_DEV : MOUNT_BIND;
	mount.flags = table->mounts[sourceMount].flags & ~MNT_LOCKED;
	mount.root = source.vnode;
	vfs_acquire_vnode(mount.root);
	mount.root_device = sourceStat.st_dev;
	mount.root_node = sourceStat.st_ino;
	mount.root_is_dir = S_ISDIR(sourceStat.st_mode);
	mount.point = target.vnode;
	vfs_acquire_vnode(mount.point);
	mount.point_device = targetStat.st_dev;
	mount.point_node = targetStat.st_ino;
	mount.path = strdup(target.path != NULL ? target.path : "/");
	mount.fs_root = fs_root_of(source.vnode, S_ISDIR(sourceStat.st_mode),
		source.name);
	fresh->count++;
	if (mount.path == NULL || mount.fs_root == NULL) {
		table_put(fresh);
		return -LX_ENOMEM;
	}

	if (recursive && belowCount > 0) {
		// copy_tree(): the mounts below the source, under the new mount,
		// with their own new IDs; a child of the source mount itself hangs
		// off the new one
		int32* ids = (int32*)malloc(sizeof(int32) * table->count);
		if (ids == NULL) {
			table_put(fresh);
			return -LX_ENOMEM;
		}
		for (int32 i = 0; i < table->count; i++)
			ids[i] = below[i] ? new_mount_id() : -1;
		for (int32 i = 0; i < table->count; i++) {
			if (!below[i])
				continue;
			ns_mount& copy = fresh->mounts[fresh->count];
			if (!mount_copy(copy, table->mounts[i])) {
				free(ids);
				table_put(fresh);
				return -LX_ENOMEM;
			}
			fresh->count++;
			copy.id = ids[i];
			int32 parent = index_of(table, table->mounts[i].parent_id);
			copy.parent_id = parent == sourceMount ? mount.id : ids[parent];
			// the path: below the target instead of the source
			free(copy.path);
			copy.path = NULL;
			char* relative = (char*)malloc(B_PATH_NAME_LENGTH);
			if (relative != NULL) {
				const char* sourceRoot = table->mounts[i].path;
				size_t sourceLength = strlen(source.path != NULL
					? source.path : "");
				const char* tail = sourceRoot != NULL
					&& source.path != NULL
					&& strncmp(sourceRoot, source.path, sourceLength) == 0
					? sourceRoot + sourceLength : "";
				snprintf(relative, B_PATH_NAME_LENGTH, "%s%s",
					strcmp(mount.path, "/") == 0 && tail[0] == '/' ? ""
						: mount.path, tail);
				copy.path = relative;
			}
			if (copy.path == NULL) {
				free(ids);
				table_put(fresh);
				return -LX_ENOMEM;
			}
		}
		free(ids);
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


int64
renguin_sys_mount(uint64 userSource, uint64 userTarget, uint64 userType,
	uint64 flags, uint64 data)
{
	(void)data;
	// discard the magic
	if ((flags & LX_MS_MGC_MSK) == LX_MS_MGC_VAL)
		flags &= ~(uint64)LX_MS_MGC_MSK;
	flags &= 0xffffffff;
	if ((flags & LX_MS_NOUSER) != 0)
		return -LX_EINVAL;

	char* type = NULL;
	char typeBuffer[32];
	if (userType != 0 && (flags & (LX_MS_REMOUNT | LX_MS_BIND | LX_MS_MOVE
			| LX_MS_SHARED | LX_MS_PRIVATE | LX_MS_SLAVE
			| LX_MS_UNBINDABLE)) == 0) {
		ssize_t length = renguin_copy_string_in(typeBuffer, userType,
			sizeof(typeBuffer));
		if (length < 0 && length != B_NAME_TOO_LONG)
			return -LX_EFAULT;
		type = typeBuffer;
	}

	// the target, following links as Linux does (user_path_at() with
	// LOOKUP_FOLLOW), then onto the mounts on it (lock_mount())
	renguin_ns_path target;
	status_t status = renguin_ns_user_lookup(LX_AT_FDCWD, userTarget,
		RENGUIN_NS_FOLLOW | RENGUIN_NS_PATH, &target);
	if (status != B_OK)
		return renguin_encode(status);
	struct Putter {
		renguin_ns_path* path;
		~Putter() { renguin_ns_path_put(path); }
	} targetPutter = { &target };

	renguin_mntns* ns = current_ns();
	if (!may_mount(ns))
		return -LX_EPERM;
	if (target.in_proc) {
		// mounts on /proc's own files come with R3b's proc mounts
		return target.mount_root ? -LX_EINVAL : -LX_EINVAL;
	}
	if (target.vnode == NULL)
		return -LX_ENOENT;

	if ((flags & (LX_MS_REMOUNT | LX_MS_BIND)) == (LX_MS_REMOUNT | LX_MS_BIND))
		return remount_bind(ns, target, flags);
	if ((flags & LX_MS_REMOUNT) != 0) {
		// a remount of the file system itself: its super block belongs to
		// the first user namespace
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
		return -LX_EINVAL;		// not used by bubblewrap; R3b decides
	// a new file system: tmpfs, proc, devpts and mqueue come with R3b
	(void)type;
	return -LX_ENODEV;
}


/*!	umount2(): can_umount() and do_umount() for a mount of the calling
	team's namespace. The path must be a mount's root (EINVAL), a locked
	mount stays (EINVAL), and so does the namespace's root mount (R3b's
	pivot_root() changes that). Without MNT_DETACH a mount with mounts
	on it is EBUSY; with it, they go too. **Deviation:** Linux also says
	EBUSY for a mount with open files or working directories in it, which
	Renguin does not count; such descriptors keep working, as after
	MNT_DETACH.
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
		(flags & LX_UMOUNT_NOFOLLOW) != 0 ? 0 : RENGUIN_NS_FOLLOW, &target);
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
	if (!target.mount_root && !target.in_proc)
		return -LX_EINVAL;
	if (target.in_proc && strcmp(target.proc_path, "/proc") != 0)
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
	return renguin_encode(set_table(ns, fresh));
}


// #pragma mark - unshare, clone, setns


/*!	The calling team (single-threaded) moves into \a ns: membership, its
	data, and Haiku's I/O context root (defence in depth: Haiku's own
	walks of a host path, should one remain, stop at the namespace's root
	directory).
*/
static status_t
enter(renguin_mntns* ns)
{
	Thread* thread = thread_get_current_thread();
	status_t status = set_member(thread->team->id, ns);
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
	ns_table* table = get_table(ns);
	if (table->count > 0 && table->mounts[0].root != NULL
		&& table->mounts[0].root_is_dir) {
		vfs_set_root_vnode(table->mounts[0].root);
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
	if (data->root[0] != '\0' && current_ns() == NULL) {
		// a chroot() root in the first table: its view is copied (the root
		// mount is the chroot() directory), as Linux copies the tree with
		// the process's root in it
	}
	renguin_mntns* ns;
	status_t status = copy_namespace(data->userns, &ns);
	if (status != B_OK)
		return status == ENOSPC ? -LX_ENOSPC : -LX_ENOMEM;
	status = enter(ns);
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
	status_t status = enter(ns);
	if (status != B_OK)
		return status;
	ns_table* table = get_table(ns);
	if (table->count > 0 && table->mounts[0].root != NULL
		&& table->mounts[0].root_is_dir) {
		int fd = vfs_open_vnode_any(table->mounts[0].root, O_RDONLY, false);
		if (fd >= 0) {
			renguin_ns_set_cwd(fd, 0);
			_user_close(fd);
		}
	}
	table_put(table);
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
			if (mount.type == MOUNT_PROC) {
				fsType = "proc";
				fsSource = "proc";
				device = renguin_proc_super_magic();
				strcpy(root, "/");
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
