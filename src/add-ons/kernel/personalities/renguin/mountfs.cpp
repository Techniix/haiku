/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * The file systems a mount namespace mounts (batch 17, R3b;
 * docs/design/renguin-security-model.md section 4.3): tmpfs, devpts and
 * mqueue. Each mount of one is an instance: a volume of Haiku's ramfs that
 * covers no vnode (vfs_mount_detached()), so no path of any team reaches it;
 * the mount tables of mountns.cpp reach it through its root vnode, and so
 * do binds of it into other places and the copies of a table a new
 * namespace gets. The instance is reference-counted by those mounts; when
 * the last one goes, its volume is unmounted, at once when nothing else
 * holds a vnode of it, otherwise as soon as the last open file or working
 * directory in it goes (a kernel daemon retries each second), as Linux
 * frees a tmpfs super block with its last reference.
 *
 * - tmpfs: ramfs with "size=" (bytes) and "mode=" (mountns.cpp parses
 *   Linux's options). Every Renguin tmpfs also counts against one budget
 *   for all of them, half of the machine's memory, so that a confined team
 *   cannot fill memory through many mounts (Linux bounds tmpfs by the
 *   memory cgroup, which Renga does not have).
 * - devpts: a new instance per mount, as Linux since 4.7. Its ptys are
 *   Haiku's (the pty driver's 64 pairs); the instance numbers its own from
 *   0, and its directory names only them. Opening its ptmx opens Haiku's
 *   /dev/ptmx and records the pty under the lowest free number, holding a
 *   reference to the master's open file description: Haiku frees a pty's
 *   slot only when the last reference to its master goes
 *   (pty_free_cookie()), so the number can never come to name a pty that
 *   someone else opened later, a native terminal's included. The entry is
 *   dropped (and the reference with it) when the master is closed: then
 *   the pty's slave cannot be opened any more, as Linux removes the
 *   /dev/pts entry. The directory is an empty ramfs directory in which the
 *   instance keeps one empty file per name ("ptmx", "0", ...) for readdir;
 *   mountns.cpp's walk never looks those up: it asks the instance.
 * - mqueue: an empty directory. Since R19, mq_open() works (mqueue.cpp,
 *   on Renga's native queues, one global namespace shared with native
 *   programs), but the queues are not shown here: the file system of the
 *   team's IPC namespace has none to show and none can be made in it
 *   (EPERM, section 7).
 *
 * Reuse (rule M-6): FreeBSD's tmpfs (sys/fs/tmpfs, BSD-2-Clause) is a
 * complete file system, but Haiku's own ramfs (MIT, in tree) already is a
 * Haiku file system with VM-cache file data, mmap and attributes: it gains a
 * size limit here instead of a second RAM file system. FreeBSD's
 * Linuxulator has no devpts or mqueue file system of its own (it maps
 * /dev/pts onto FreeBSD's devfs, sys/compat/linux/linux_util.c) and no
 * per-mount instances; NetBSD's ptyfs (sys/fs/ptyfs, BSD) has instances
 * but is a file system of its own over NetBSD's tty layer, which Haiku's
 * pty driver does not have. The semantics are Linux 6.1's: mm/shmem.c
 * (shmem_parse_one(): size= with k, m, g and %, mode=), fs/devpts/inode.c
 * (newinstance, ptmxmode=, mode=, gid=; devpts_new_index() takes the
 * lowest free number), ipc/mqueue.c; no Linux code is copied.
 */


#include "renguin.h"
#include "linux_defs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <KernelExport.h>
#include <Drivers.h>

#include <fcntl.h>
#include <sys/stat.h>

#include <AutoDeleter.h>
#include <fs/fd.h>
#include <kernel.h>
#include <syscalls.h>
#include <util/AutoLock.h>
#include <vfs.h>
#include <vm/vm_page.h>


//#define TRACE_MOUNTFS
#ifdef TRACE_MOUNTFS
#	define TRACE(x...) dprintf("renguin mountfs: " x)
#else
#	define TRACE(x...) ;
#endif


static const int32 kMaxPtys = 64;			// Haiku's pty driver has 64
static const off_t kNodeCharge = 512;		// a file's kernel structures


struct pty_entry {
	file_descriptor*	master;		// a reference; NULL: the number is free
	int32				index;		// Haiku's pty index
};

struct renguin_fs_instance {
	renguin_fs_instance*	next;		// sInstances, or sPending
	int32					refs;
	int32					kind;		// RENGUIN_FS_*
	dev_t					device;
	struct vnode*			root;
	// devpts
	mutex					lock;
	pty_entry				ptys[kMaxPtys];
	struct vnode*			ptmx;		// Haiku's /dev/ptmx
	struct vnode*			tt;			// Haiku's /dev/tt (the slaves)
};

// the live instances (for TIOCGPTN, statfs and mountinfo), and the volumes
// whose instance is gone but which were still busy
static mutex sInstancesLock = MUTEX_INITIALIZER("renguin fs instances");
static renguin_fs_instance* sInstances = NULL;
struct pending_volume {
	pending_volume*	next;
	dev_t			device;
};
static pending_volume* sPending = NULL;
static bool sDaemonRegistered = false;


// #pragma mark - the reaper


static void
reap_pending(void* /*arg*/, int /*iteration*/)
{
	pending_volume* list;
	{
		MutexLocker locker(sInstancesLock);
		list = sPending;
		sPending = NULL;
	}
	pending_volume* keep = NULL;
	while (list != NULL) {
		pending_volume* entry = list;
		list = list->next;
		status_t status = vfs_unmount_detached(entry->device);
		if (status == B_BUSY) {
			entry->next = keep;
			keep = entry;
		} else {
			TRACE("volume %" B_PRIdDEV " unmounted late: %s\n",
				entry->device, strerror(status));
			free(entry);
		}
	}
	if (keep != NULL) {
		MutexLocker locker(sInstancesLock);
		pending_volume* last = keep;
		while (last->next != NULL)
			last = last->next;
		last->next = sPending;
		sPending = keep;
	}
}


void
renguin_fs_instances_init()
{
	if (register_kernel_daemon(reap_pending, NULL, 10) == B_OK)
		sDaemonRegistered = true;
}


void
renguin_fs_instances_uninit()
{
	if (sDaemonRegistered)
		unregister_kernel_daemon(reap_pending, NULL);
	sDaemonRegistered = false;
}


// #pragma mark - devpts


static void devpts_drop(renguin_fs_instance* instance, int32 number);


//! A kernel descriptor of the instance's root directory.
static int
root_dir_fd(renguin_fs_instance* instance)
{
	return vfs_open_vnode_any(instance->root, O_RDONLY | O_CLOEXEC, true);
}


//! The empty file readdir shows for \a name (made or removed).
static void
placeholder(renguin_fs_instance* instance, const char* name, bool make)
{
	int dir = root_dir_fd(instance);
	if (dir < 0)
		return;
	if (make) {
		int fd = _kern_open(dir, name, O_WRONLY | O_CREAT | O_EXCL
			| O_CLOEXEC, 0);
		if (fd >= 0)
			_kern_close(fd);
	} else
		_kern_unlink(dir, name);
	_kern_close(dir);
}


static status_t
devpts_init(renguin_fs_instance* instance)
{
	status_t status = vfs_get_vnode_from_path("/dev/ptmx", true,
		&instance->ptmx);
	if (status != B_OK)
		return status;
	status = vfs_get_vnode_from_path("/dev/tt", true, &instance->tt);
	if (status != B_OK) {
		vfs_put_vnode(instance->ptmx);
		instance->ptmx = NULL;
		return status;
	}
	placeholder(instance, "ptmx", true);
	return B_OK;
}


//! Whether the master of \a entry is still open (under the instance lock).
static bool
entry_live(const pty_entry& entry)
{
	return entry.master != NULL && atomic_get(&entry.master->open_count) > 0;
}


//! Drops the entries whose master was closed (under the instance lock).
static void
devpts_prune(renguin_fs_instance* instance)
{
	for (int32 i = 0; i < kMaxPtys; i++) {
		if (instance->ptys[i].master != NULL && !entry_live(instance->ptys[i]))
			devpts_drop(instance, i);
	}
}


static void
devpts_drop(renguin_fs_instance* instance, int32 number)
{
	pty_entry& entry = instance->ptys[number];
	if (entry.master == NULL)
		return;
	put_fd(entry.master);
	entry.master = NULL;
	entry.index = -1;
	char name[16];
	snprintf(name, sizeof(name), "%" B_PRId32, number);
	placeholder(instance, name, false);
}


status_t
renguin_devpts_lookup(renguin_fs_instance* instance, const char* name,
	struct vnode** _vnode, bool* _isPtmx)
{
	*_isPtmx = false;
	if (instance == NULL || instance->kind != RENGUIN_FS_DEVPTS)
		return B_ENTRY_NOT_FOUND;
	if (strcmp(name, "ptmx") == 0) {
		*_isPtmx = true;
		*_vnode = instance->ptmx;
		vfs_acquire_vnode(*_vnode);
		return B_OK;
	}
	int32 number = 0;
	const char* p = name;
	if (*p < '0' || *p > '9' || (p[0] == '0' && p[1] != '\0'))
		return B_ENTRY_NOT_FOUND;
	for (; *p >= '0' && *p <= '9'; p++) {
		number = number * 10 + (*p - '0');
		if (number >= kMaxPtys)
			return B_ENTRY_NOT_FOUND;
	}
	if (*p != '\0')
		return B_ENTRY_NOT_FOUND;

	MutexLocker locker(instance->lock);
	pty_entry& entry = instance->ptys[number];
	if (entry.master == NULL)
		return B_ENTRY_NOT_FOUND;
	if (!entry_live(entry)) {
		devpts_drop(instance, number);
		return B_ENTRY_NOT_FOUND;
	}
	// Haiku's slave of that pty; the entry's reference keeps the slot from
	// being reused while it is looked up and opened
	char slave[8];
	snprintf(slave, sizeof(slave), "%c%" B_PRIx32,
		(char)('p' + entry.index / 16), entry.index % 16);
	dev_t device;
	ino_t node;
	vfs_vnode_to_node_ref(instance->tt, &device, &node);
	return vfs_entry_ref_to_vnode(device, node, slave, _vnode);
}


/*!	Step 2c review: whether the pty open as kernel descriptor \a fd is
	still a live one of \a instance. A slave looked up by name is opened
	after renguin_devpts_lookup() let go of the lock; if its master was
	closed in between, Haiku may have given the index to another session.
*/
bool
renguin_devpts_holds(renguin_fs_instance* instance, int fd)
{
	if (instance == NULL || instance->kind != RENGUIN_FS_DEVPTS)
		return false;
	int32 index;
	if (renguin_tty_index_kernel(fd, &index) != B_OK)
		return false;
	MutexLocker locker(instance->lock);
	for (int32 i = 0; i < kMaxPtys; i++) {
		const pty_entry& entry = instance->ptys[i];
		if (entry.master != NULL && entry.index == index)
			return entry_live(entry);
	}
	return false;
}


int64
renguin_devpts_register(renguin_fs_instance* instance, int fd,
	bool kernel)
{
	if (instance == NULL || instance->kind != RENGUIN_FS_DEVPTS)
		return -LX_EINVAL;
	// PR #108 review, second round: \a kernel: a kernel descriptor, not
	// yet published in the team's table (whose numbers a sibling thread
	// can give to another open at any time)
	int32 index;
	status_t status = kernel
		? renguin_tty_index_kernel(fd, &index)
		: renguin_tty_index(fd, &index);
	if (status != B_OK)
		return renguin_encode(status);
	file_descriptor* descriptor = get_fd(get_current_io_context(kernel), fd);
	if (descriptor == NULL)
		return -LX_EBADF;

	MutexLocker locker(instance->lock);
	devpts_prune(instance);
	int32 number = -1;
	for (int32 i = 0; i < kMaxPtys; i++) {
		if (instance->ptys[i].master == NULL) {
			number = i;
			break;
		}
	}
	if (number < 0) {
		locker.Unlock();
		put_fd(descriptor);
		return -LX_ENOSPC;
	}
	instance->ptys[number].master = descriptor;
		// keeps the reference get_fd() gave
	instance->ptys[number].index = index;
	char name[16];
	snprintf(name, sizeof(name), "%" B_PRId32, number);
	placeholder(instance, name, true);
	TRACE("devpts %" B_PRIdDEV ": pty %" B_PRId32 " is Haiku's %" B_PRId32
		"\n", instance->device, number, index);
	return number;
}


bool
renguin_devpts_number(int32 index, uint32* _number)
{
	MutexLocker locker(sInstancesLock);
	for (renguin_fs_instance* instance = sInstances; instance != NULL;
			instance = instance->next) {
		if (instance->kind != RENGUIN_FS_DEVPTS)
			continue;
		MutexLocker instanceLocker(instance->lock);
		for (int32 i = 0; i < kMaxPtys; i++) {
			if (instance->ptys[i].master != NULL
				&& instance->ptys[i].index == index
				&& entry_live(instance->ptys[i])) {
				*_number = i;
				return true;
			}
		}
	}
	return false;
}


//! The kernel daemon: entries of closed masters go, so their slots do too.
static void
prune_all(void* /*arg*/, int /*iteration*/)
{
	MutexLocker locker(sInstancesLock);
	for (renguin_fs_instance* instance = sInstances; instance != NULL;
			instance = instance->next) {
		if (instance->kind != RENGUIN_FS_DEVPTS)
			continue;
		MutexLocker instanceLocker(instance->lock);
		devpts_prune(instance);
	}
}


// #pragma mark - instances


//! The one budget of every Renguin tmpfs: half the memory.
static off_t
tmpfs_budget()
{
	static off_t sBudget = 0;
	if (sBudget == 0)
		sBudget = (off_t)vm_page_num_pages() * B_PAGE_SIZE / 2;
	return sBudget;
}


/*!	R6 (review of PR #109, finding 5): a tmpfs mounted at the host path
	\a path (a directory), in the same budget as every Renguin tmpfs, with
	the root's \a mode; its device in \a _device. For /dev/shm
	(path.cpp), which the first table reaches by host path.
*/
status_t
renguin_fs_mount_tmpfs(const char* path, mode_t mode, dev_t* _device)
{
	char args[128];
	snprintf(args, sizeof(args), "size=%" B_PRIdOFF ",group=%" B_PRIdOFF
		",node_charge=%" B_PRIdOFF ",mode=%o", tmpfs_budget(), tmpfs_budget(),
		kNodeCharge, (unsigned)(mode & 07777));
	dev_t device = _kern_mount(path, NULL, "ramfs", 0, args,
		strlen(args) + 1);
	if (device < 0)
		return device;
	*_device = device;
	return B_OK;
}


status_t
renguin_fs_instance_new(int32 kind, off_t size, mode_t mode,
	renguin_fs_instance** _instance)
{
	renguin_fs_instance* instance = (renguin_fs_instance*)calloc(1,
		sizeof(renguin_fs_instance));
	if (instance == NULL)
		return B_NO_MEMORY;
	instance->refs = 1;
	instance->kind = kind;
	for (int32 i = 0; i < kMaxPtys; i++)
		instance->ptys[i].index = -1;
	mutex_init(&instance->lock, "renguin fs instance");

	// every Renguin tmpfs counts against one budget too: half the memory
	const off_t sBudget = tmpfs_budget();
	char args[128];
	if (kind == RENGUIN_FS_TMPFS) {
		snprintf(args, sizeof(args), "size=%" B_PRIdOFF ",group=%" B_PRIdOFF
			",node_charge=%" B_PRIdOFF, size > 0 ? size : sBudget, sBudget,
			kNodeCharge);
	} else {
		// devpts and mqueue: placeholders only
		snprintf(args, sizeof(args), "size=%d,group=%" B_PRIdOFF
			",node_charge=%" B_PRIdOFF, 256 * 1024, sBudget, kNodeCharge);
	}
	if (mode != 0) {
		size_t length = strlen(args);
		snprintf(args + length, sizeof(args) - length, ",mode=%o",
			(unsigned)(mode & 07777));
	}
	status_t status = vfs_mount_detached("ramfs", args, &instance->device,
		&instance->root);
	if (status != B_OK) {
		mutex_destroy(&instance->lock);
		free(instance);
		return status;
	}
	if (kind == RENGUIN_FS_DEVPTS) {
		status = devpts_init(instance);
		if (status != B_OK) {
			vfs_put_vnode(instance->root);
			vfs_unmount_detached(instance->device);
			mutex_destroy(&instance->lock);
			free(instance);
			return status;
		}
	}

	MutexLocker locker(sInstancesLock);
	instance->next = sInstances;
	sInstances = instance;
	if (kind == RENGUIN_FS_DEVPTS) {
		static bool sPruning = false;
		if (!sPruning
			&& register_kernel_daemon(prune_all, NULL, 10) == B_OK) {
			sPruning = true;
		}
	}
	TRACE("new instance %" B_PRId32 " on %" B_PRIdDEV "\n", kind,
		instance->device);
	*_instance = instance;
	return B_OK;
}


renguin_fs_instance*
renguin_fs_instance_acquire(renguin_fs_instance* instance)
{
	if (instance != NULL)
		atomic_add(&instance->refs, 1);
	return instance;
}


void
renguin_fs_instance_put(renguin_fs_instance* instance)
{
	if (instance == NULL || atomic_add(&instance->refs, -1) != 1)
		return;
	{
		MutexLocker locker(sInstancesLock);
		for (renguin_fs_instance** link = &sInstances; *link != NULL;
				link = &(*link)->next) {
			if (*link == instance) {
				*link = instance->next;
				break;
			}
		}
	}
	if (instance->kind == RENGUIN_FS_DEVPTS) {
		MutexLocker locker(instance->lock);
		for (int32 i = 0; i < kMaxPtys; i++) {
			if (instance->ptys[i].master != NULL) {
				put_fd(instance->ptys[i].master);
				instance->ptys[i].master = NULL;
			}
		}
		locker.Unlock();
		vfs_put_vnode(instance->ptmx);
		vfs_put_vnode(instance->tt);
	}
	vfs_put_vnode(instance->root);
	dev_t device = instance->device;
	mutex_destroy(&instance->lock);
	free(instance);

	status_t status = vfs_unmount_detached(device);
	if (status == B_BUSY) {
		// an open file or a working directory in it: later
		pending_volume* entry = (pending_volume*)malloc(
			sizeof(pending_volume));
		if (entry != NULL) {
			entry->device = device;
			MutexLocker locker(sInstancesLock);
			entry->next = sPending;
			sPending = entry;
		} else {
			dprintf("renguin: volume %" B_PRIdDEV " stays mounted (no "
				"memory)\n", device);
		}
	}
	TRACE("instance on %" B_PRIdDEV " gone: %s\n", device, strerror(status));
}


struct vnode*
renguin_fs_instance_root(renguin_fs_instance* instance)
{
	return instance->root;
}


int32
renguin_fs_instance_kind(renguin_fs_instance* instance)
{
	return instance != NULL ? instance->kind : -1;
}


int32
renguin_fs_kind_of_device(dev_t device)
{
	MutexLocker locker(sInstancesLock);
	for (renguin_fs_instance* instance = sInstances; instance != NULL;
			instance = instance->next) {
		if (instance->device == device)
			return instance->kind;
	}
	return -1;
}


// #pragma mark - Linux's options


//! A number with Linux's memparse() suffixes (k, m, g, t, p, e); false: bad
static bool
parse_size(const char* text, size_t length, uint64* _value, bool* _percent)
{
	*_percent = false;
	if (length == 0)
		return false;
	uint64 value = 0;
	size_t i = 0;
	for (; i < length && text[i] >= '0' && text[i] <= '9'; i++) {
		uint64 next = value * 10 + (text[i] - '0');
		if (next / 10 != value)
			return false;
		value = next;
	}
	if (i == 0)
		return false;
	if (i < length) {
		int shift = 0;
		switch (text[i]) {
			case 'k': case 'K': shift = 10; break;
			case 'm': case 'M': shift = 20; break;
			case 'g': case 'G': shift = 30; break;
			case 't': case 'T': shift = 40; break;
			case 'p': case 'P': shift = 50; break;
			case 'e': case 'E': shift = 60; break;
			case '%': *_percent = true; break;
			default: return false;
		}
		if (shift > 0) {
			if (value > (~(uint64)0 >> shift))
				return false;
			value <<= shift;
		}
		i++;
	}
	if (i != length)
		return false;
	*_value = value;
	return true;
}


static bool
option_is(const char* option, size_t length, const char* name)
{
	size_t nameLength = strlen(name);
	return length >= nameLength && memcmp(option, name, nameLength) == 0
		&& (length == nameLength || option[nameLength] == '=');
}


/*!	Linux's options of a new tmpfs, devpts or mqueue mount (the data
	argument, a string). tmpfs: size= (bytes, k/m/g..., or % of memory),
	mode= (octal); nr_inodes= is accepted as Linux's default only (0 or
	absent); devpts: newinstance, ptmxmode=, mode=, gid=, max= (accepted:
	Renguin reports devfs's modes; section 7); mqueue: none. Anything else
	is EINVAL, as Linux's fs_parse() says for an unknown parameter.
*/
int64
renguin_fs_parse_options(int32 kind, const char* data, off_t* _size,
	mode_t* _mode)
{
	*_size = 0;
	*_mode = 0;
	if (data == NULL)
		return 0;
	const char* p = data;
	while (*p != '\0') {
		const char* option = p;
		while (*p != '\0' && *p != ',')
			p++;
		size_t length = p - option;
		if (*p == ',')
			p++;
		if (length == 0)
			continue;
		const char* equals = (const char*)memchr(option, '=', length);
		const char* value = equals != NULL ? equals + 1 : NULL;
		size_t valueLength = equals != NULL ? length - (value - option) : 0;

		if (kind == RENGUIN_FS_TMPFS) {
			if (option_is(option, length, "size") && value != NULL) {
				uint64 size;
				bool percent;
				if (!parse_size(value, valueLength, &size, &percent))
					return -LX_EINVAL;
				if (percent) {
					if (size > 100)
						return -LX_EINVAL;
					size = (uint64)vm_page_num_pages() * B_PAGE_SIZE * size
						/ 100;
				}
				// Linux rounds up to pages; size=0 is "no limit", which
				// Renguin keeps at the default (half the memory)
				*_size = (off_t)size;
				continue;
			}
			if (option_is(option, length, "mode") && value != NULL) {
				uint32 mode = 0;
				for (size_t i = 0; i < valueLength; i++) {
					if (value[i] < '0' || value[i] > '7' || mode > 07777)
						return -LX_EINVAL;
					mode = mode * 8 + (value[i] - '0');
				}
				if (valueLength == 0 || mode > 07777)
					return -LX_EINVAL;
				*_mode = (mode_t)(mode | S_IFDIR);
				continue;
			}
			if (option_is(option, length, "nr_inodes") && value != NULL) {
				uint64 count;
				bool percent;
				if (!parse_size(value, valueLength, &count, &percent)
					|| percent || count != 0) {
					// a limit Renguin does not keep (rule 2.1)
					return -LX_EINVAL;
				}
				continue;
			}
			return -LX_EINVAL;
		}
		if (kind == RENGUIN_FS_DEVPTS) {
			if (length == 11 && memcmp(option, "newinstance", 11) == 0)
				continue;
			if ((option_is(option, length, "ptmxmode")
					|| option_is(option, length, "mode")
					|| option_is(option, length, "gid")
					|| option_is(option, length, "max")) && value != NULL
				&& valueLength > 0) {
				for (size_t i = 0; i < valueLength; i++) {
					if (value[i] < '0' || value[i] > '9')
						return -LX_EINVAL;
				}
				continue;
			}
			return -LX_EINVAL;
		}
		return -LX_EINVAL;
	}
	return 0;
}
