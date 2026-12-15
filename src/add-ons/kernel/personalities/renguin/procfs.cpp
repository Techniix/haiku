/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * A Linux /proc, generated on demand.
 *
 * FreeBSD counterpart: sys/compat/linprocfs/linprocfs.c, a pseudo file system
 * mounted at /compat/linux/proc. Renguin intercepts /proc paths in the system
 * calls that take paths instead, which needs no file system add-on and no
 * mount:
 *
 * - Files: open() generates the content and returns a descriptor of
 *   Renguin's own holding it (open_content(): no name, no node), so reads,
 *   seeks and fstat() behave as for a regular file. Linux /proc files are
 *   snapshots taken at open time too.
 * - Directories: open() returns a descriptor of Renguin's own too
 *   (open_dir(), R3a): the /proc directory's path and the read position
 *   are in it, and its read_dir hook and getdents64 list the directory.
 *   Before R3a it was a descriptor of one fixed placeholder directory in
 *   Haiku's world-writable temporary directory, tracked by descriptor
 *   number in a table per team; another team could replace the
 *   placeholder, and a descriptor number reused behind the table's back
 *   could stand for the wrong directory.
 * - Symbolic links (self, <pid>/exe, <pid>/fd/<n>, ...): readlink() answers,
 *   stat() and open() follow them.
 * - stat()/access() of any /proc path are answered from the same table.
 *
 * Paths are checked before the Linux-root translation in path.cpp: /proc in
 * a Linux userland (Alpine's has an empty /proc directory) must never be
 * looked up on disk.
 *
 * What is provided is what command-line tools read: cpuinfo, meminfo,
 * uptime, loadavg, stat, version, filesystems, mounts, the process
 * directories (stat, status, statm, cmdline, environ, comm, maps, mounts,
 * mountinfo, cgroup, exe, cwd, root, fd/, task/) and a few /proc/sys values.
 *
 * batch 17 (R2): uid_map, gid_map and setgroups, and ns/user, belong to the
 * user namespaces (userns.cpp), which opens them: the map and setgroups
 * files have a write path there (one write() per open file, checked with
 * the opener's credentials), ns/user descriptors are what setns() takes.
 */


#include "renguin.h"
#include "linux_defs.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <KernelExport.h>
#include <NodeMonitor.h>
#include <OS.h>
#include <fs_info.h>
#include <image.h>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>

#include <fs/fd.h>
#include <kernel.h>
#include <syscalls.h>
#include <team.h>
#include <thread.h>
#include <AutoDeleter.h>
#include <util/AutoLock.h>
#include <util/ThreadAutoLock.h>
#include <util/Random.h>
#include <real_time_clock.h>
#include <smp.h>
#include <vfs.h>
#include <kimage.h>


#define PROC_ROOT				"/proc"
#define PROC_SUPER_MAGIC		0x9fa0
#define PROC_DEVICE				((dev_t)0x70726f63)	// "proc"
#define SYS_ROOT				"/sys"
#define SYS_DEVICE				((dev_t)0x73797366)	// "sysf"

static const size_t kMaxProcPath = RENGUIN_PROC_PATH_MAX;
static const size_t kMaxContent = 1024 * 1024;
static const char* const kInvalidPath = "/proc/\x01";	// never exists

static bool content_names(int fd, char* path, size_t size, char* reopen,
	size_t reopenSize);
static bool proc_dir_for_fd(int fd, char* path, size_t pathSize);
static char sBootID[37];


enum proc_type {
	PROC_NONE = 0,
	PROC_DIR,
	PROC_FILE,
	PROC_LINK
};

enum proc_kind {
	KIND_NONE = 0,
	KIND_ROOT,
	KIND_ROOT_FILE,		// name in node.name
	KIND_SYS,			// /proc/sys tree, relative path in node.name
	KIND_LINK_SELF,
	KIND_LINK_THREAD_SELF,
	KIND_LINK_MOUNTS,
	KIND_PID_DIR,
	KIND_PID_FILE,		// name in node.name
	KIND_PID_EXE,
	KIND_PID_CWD,
	KIND_PID_ROOT,
	KIND_PID_FD_DIR,
	KIND_PID_FD,		// fd in node.fd
	KIND_PID_FDINFO_DIR,	// R6: /proc/<pid>/fdinfo
	KIND_PID_FDINFO,	// R6: /proc/<pid>/fdinfo/<fd>, fd in node.fd
	KIND_PID_TASK_DIR,
	KIND_TASK_DIR,		// tid in node.tid
	KIND_TASK_FILE,		// name in node.name
	KIND_PID_NS_DIR,	// R2: /proc/<pid>/ns
	KIND_PID_NS,		// R2: /proc/<pid>/ns/user; R3a: and ns/mnt (name)
	KIND_SYSFS			// R8: anything in /sys (sysfs.cpp), canonical path
};

struct proc_node {
	proc_type	type;
	proc_kind	kind;
	team_id		pid;
	thread_id	tid;
	int			fd;
	char		name[40];
	char		path[kMaxProcPath];		// canonical, "self" resolved
};


static const char* const kRootFiles[] = {
	"cpuinfo", "meminfo", "uptime", "loadavg", "stat", "version",
	"filesystems", "cmdline", "swaps", NULL
};

static const char* const kPidFiles[] = {
	"cmdline", "comm", "environ", "maps", "mounts", "mountinfo", "stat",
	"statm", "status", "cgroup", "oom_score_adj", "uid_map", "gid_map",
	"setgroups", "mem", NULL
};


//! R2: the files userns.cpp opens
static bool
is_userns_file(const char* name)
{
	return strcmp(name, "uid_map") == 0 || strcmp(name, "gid_map") == 0
		|| strcmp(name, "setgroups") == 0;
}

static const char* const kTaskFiles[] = {
	"comm", "stat", "status", "mem", NULL
};

// The /proc/sys tree: directories end in '/'.
static const char* const kSysTree[] = {
	"kernel/", "kernel/osrelease", "kernel/ostype", "kernel/hostname",
	"kernel/domainname",
	"kernel/version", "kernel/pid_max", "kernel/threads-max",
	"kernel/ngroups_max", "kernel/cap_last_cap", "kernel/overflowuid",
	"kernel/overflowgid", "kernel/random/",
	"kernel/random/uuid", "kernel/random/boot_id",
	"kernel/random/entropy_avail", "kernel/yama/", "kernel/yama/ptrace_scope",
	"vm/", "vm/overcommit_memory",
	"vm/max_map_count", "fs/", "fs/file-max", "fs/nr_open", "fs/inotify/",
	"fs/inotify/max_user_watches", "fs/inotify/max_queued_events",
	"user/", "user/max_user_namespaces", "user/max_mnt_namespaces",
	"user/max_pid_namespaces", "user/max_net_namespaces",
	"user/max_uts_namespaces", "user/max_ipc_namespaces",
	"user/max_cgroup_namespaces", NULL
};


// #pragma mark - text buffer


struct proc_buffer {
	char*	data;
	size_t	size;
	size_t	capacity;
	bool	failed;

	proc_buffer() : data(NULL), size(0), capacity(0), failed(false) {}
	~proc_buffer() { free(data); }

	void Printf(const char* format, ...)
	{
		if (failed)
			return;
		for (int attempt = 0; attempt < 2; attempt++) {
			va_list args;
			va_start(args, format);
			int length = vsnprintf(data + size, capacity - size, format,
				args);
			va_end(args);
			if (length < 0) {
				failed = true;
				return;
			}
			if (size + length < capacity) {
				size += length;
				return;
			}
			if (!Grow(size + length + 1))
				return;
		}
	}

	void Append(const void* bytes, size_t length)
	{
		if (failed || !Grow(size + length + 1))
			return;
		memcpy(data + size, bytes, length);
		size += length;
		data[size] = '\0';
	}

	bool Grow(size_t needed)
	{
		if (needed <= capacity)
			return true;
		if (needed > kMaxContent) {
			failed = true;
			return false;
		}
		size_t newCapacity = max_c(needed, max_c(capacity * 2, (size_t)1024));
		newCapacity = min_c(newCapacity, kMaxContent);
		char* newData = (char*)realloc(data, newCapacity);
		if (newData == NULL) {
			failed = true;
			return false;
		}
		data = newData;
		capacity = newCapacity;
		return true;
	}
};


// #pragma mark - paths


static bool
parse_id(const char* text, int32* _id)
{
	if (*text < '0' || *text > '9')
		return false;
	int64 value = 0;
	for (; *text != '\0'; text++) {
		if (*text < '0' || *text > '9')
			return false;
		value = value * 10 + (*text - '0');
		if (value > INT32_MAX)
			return false;
	}
	*_id = (int32)value;
	return true;
}


/*!	Normalizes an absolute path lexically: collapses "//" and ".", applies
	"..". Returns false if the result doesn't fit.
*/
static bool
normalize(const char* path, char* out, size_t outSize)
{
	size_t length = 0;
	out[length] = '\0';
	const char* p = path;
	while (*p != '\0') {
		while (*p == '/')
			p++;
		if (*p == '\0')
			break;
		const char* start = p;
		while (*p != '\0' && *p != '/')
			p++;
		size_t componentLength = p - start;
		if (componentLength == 1 && start[0] == '.')
			continue;
		if (componentLength == 2 && start[0] == '.' && start[1] == '.') {
			while (length > 0 && out[length - 1] != '/')
				length--;
			if (length > 0)
				length--;
			out[length] = '\0';
			continue;
		}
		if (length + 1 + componentLength + 1 > outSize)
			return false;
		out[length++] = '/';
		memcpy(out + length, start, componentLength);
		length += componentLength;
		out[length] = '\0';
	}
	if (length == 0) {
		if (outSize < 2)
			return false;
		strcpy(out, "/");
	}
	return true;
}


//! R8: whether the directory \a fd is "/" as the program sees it.
static bool
fd_is_root(int fd)
{
	struct stat fdStat;
	if (fd < 0 || vfs_read_stat(fd, NULL, false, &fdStat, false) != B_OK
		|| !S_ISDIR(fdStat.st_mode)) {
		return false;
	}
	renguin_team* data = renguin_current_team();
	struct stat st;
	if (data != NULL && data->have_linux_root
		&& vfs_read_stat(-1, renguin_root_prefix(), true, &st, true)
			== B_OK) {
		return st.st_dev == fdStat.st_dev && st.st_ino == fdStat.st_ino;
	}
	return vfs_read_stat(-1, "/", true, &st, true) == B_OK
		&& st.st_dev == fdStat.st_dev && st.st_ino == fdStat.st_ino;
}


//! Whether the working directory is "/" as the program sees it.
static bool
cwd_is_root()
{
	dev_t device;
	ino_t node;
	if (vfs_get_cwd(&device, &node) != B_OK)
		return false;
	renguin_team* data = renguin_current_team();
	struct stat st;
	if (data != NULL && data->have_linux_root
		&& vfs_read_stat(-1, renguin_root_prefix(), true, &st, true)
			== B_OK) {
		return st.st_dev == device && st.st_ino == node;
	}
	return vfs_read_stat(-1, "/", true, &st, true) == B_OK
		&& st.st_dev == device && st.st_ino == node;
}


bool
renguin_proc_path(int dirfd, const char* rawPath, char* procPath,
	size_t procPathSize)
{
	if (rawPath[0] == '\0')
		return false;		// empty paths: the callers' AT_EMPTY_PATH rules

	bool fromProcDir = false;
	char base[kMaxProcPath];
	if (rawPath[0] == '/') {
		if (strncmp(rawPath, "/proc", 5) != 0
			&& (strncmp(rawPath, SYS_ROOT, 4) != 0
				|| (rawPath[4] != '\0' && rawPath[4] != '/'))
			&& strncmp(rawPath, "//", 2) != 0
			&& strncmp(rawPath, "/.", 2) != 0) {
			return false;		// the common case, quickly
		}
	} else if (proc_dir_for_fd(dirfd, base, sizeof(base))) {
		fromProcDir = true;
	} else {
		// "proc/..." or "sys/..." from the root directory ("cd / && cat
		// proc/uptime"), or (R8) relative to a descriptor of the root
		// directory: systemd's chase() walks /sys from open("/")
		const char* p = rawPath;
		while (p[0] == '.' && p[1] == '/')
			p += 2;
		bool proc = strncmp(p, "proc", 4) == 0
			&& (p[4] == '\0' || p[4] == '/');
		bool sys = strncmp(p, "sys", 3) == 0 && (p[3] == '\0' || p[3] == '/');
		if (!proc && !sys)
			return false;
		if (dirfd == LX_AT_FDCWD ? !cwd_is_root() : !fd_is_root(dirfd))
			return false;
	}

	// Heap buffers: this runs deep in many system calls.
	char* joined = (char*)malloc(B_PATH_NAME_LENGTH * 2);
	if (joined == NULL)
		return false;
	MemoryDeleter joinedDeleter(joined);
	char* normalized = joined + B_PATH_NAME_LENGTH;

	int length;
	if (rawPath[0] == '/')
		length = snprintf(joined, B_PATH_NAME_LENGTH, "%s", rawPath);
	else if (!fromProcDir)
		length = snprintf(joined, B_PATH_NAME_LENGTH, "/%s", rawPath);
	else
		length = snprintf(joined, B_PATH_NAME_LENGTH, "%s/%s", base, rawPath);

	bool ok = length > 0 && length < B_PATH_NAME_LENGTH
		&& normalize(joined, normalized, B_PATH_NAME_LENGTH)
		&& (strcmp(normalized, PROC_ROOT) == 0
			|| strncmp(normalized, PROC_ROOT "/", 6) == 0
			|| strcmp(normalized, SYS_ROOT) == 0
			|| strncmp(normalized, SYS_ROOT "/", 5) == 0);
	// A trailing "/", "/." or "/.." makes the last component a directory
	// that is looked through (lstat("/proc/self/") is the directory).
	size_t rawLength = strlen(rawPath);
	bool trailing = rawPath[rawLength - 1] == '/'
		|| (rawLength >= 2 && strcmp(rawPath + rawLength - 2, "/.") == 0)
		|| (rawLength >= 3 && strcmp(rawPath + rawLength - 3, "/..") == 0)
		|| strcmp(rawPath, ".") == 0 || strcmp(rawPath, "..") == 0;
	if (ok && strlen(normalized) + (trailing ? 1 : 0) < procPathSize) {
		strcpy(procPath, normalized);
		if (trailing)
			strcat(procPath, "/");
		return true;
	}

	if (fromProcDir) {
		// Relative to a /proc directory FD but leading elsewhere (or too
		// long): never resolve it against the placeholder directory the FD
		// is really open on. Not found.
		strlcpy(procPath, kInvalidPath, procPathSize);
		return true;
	}
	return false;
}


static bool
team_exists(team_id id)
{
	team_info info;
	return get_team_info(id, &info) == B_OK;
}


static bool
thread_in_team(team_id team, thread_id tid)
{
	thread_info info;
	return get_thread_info(tid, &info) == B_OK && info.team == team;
}


static bool
in_list(const char* const* list, const char* name)
{
	for (int i = 0; list[i] != NULL; i++) {
		if (strcmp(list[i], name) == 0)
			return true;
	}
	return false;
}


/*!	Looks up a /proc path. "self" and "thread-self" are followed wherever
	they appear except as the last component with \a followLeaf false; other
	links are reported as links (the caller follows them).
*/
static bool
lookup(const char* procPath, bool followLeaf, proc_node* node)
{
	memset(node, 0, sizeof(*node));
	node->fd = -1;

	// A trailing slash (see renguin_proc_path()): follow the last
	// component, and it must be a directory.
	size_t pathLength = strlen(procPath);
	bool mustBeDirectory = pathLength > 1 && procPath[pathLength - 1] == '/';
	if (mustBeDirectory) {
		char trimmed[kMaxProcPath];
		strlcpy(trimmed, procPath, min_c(sizeof(trimmed), pathLength));
		if (!lookup(trimmed, true, node))
			return false;
		return node->type == PROC_DIR;
	}

	// R8: /sys is sysfs.cpp's
	if (strncmp(procPath, SYS_ROOT, 4) == 0
		&& (procPath[4] == '\0' || procPath[4] == '/')) {
		int32 type = renguin_sysfs_lookup(procPath, followLeaf, node->path,
			sizeof(node->path));
		if (type == RENGUIN_SYSFS_NONE)
			return false;
		node->kind = KIND_SYSFS;
		node->type = type == RENGUIN_SYSFS_DIR ? PROC_DIR
			: type == RENGUIN_SYSFS_LINK ? PROC_LINK : PROC_FILE;
		return true;
	}

	// Split into components after "/proc".
	char rest[kMaxProcPath * 2];
	strlcpy(rest, procPath + strlen(PROC_ROOT), sizeof(rest));
	char* components[8];
	int count = 0;
	char* save = NULL;
	for (char* c = strtok_r(rest, "/", &save); c != NULL;
			c = strtok_r(NULL, "/", &save)) {
		if (count == (int)B_COUNT_OF(components))
			return false;
		components[count++] = c;
	}

	Thread* thread = thread_get_current_thread();
	team_id self = thread->team->id;

	// Resolve self and thread-self. R4: as the caller's PID namespace
	// numbers them; a number in the path is one of its numbers too.
	char selfText[16], tidText[16];
	snprintf(selfText, sizeof(selfText), "%" B_PRId32,
		renguin_pid_view(self));
	snprintf(tidText, sizeof(tidText), "%" B_PRId32,
		renguin_self_tid(thread));
	char* expanded[10];
	int expandedCount = 0;
	for (int i = 0; i < count; i++) {
		bool leaf = i == count - 1;
		if (i == 0 && strcmp(components[0], "self") == 0
			&& (!leaf || followLeaf)) {
			expanded[expandedCount++] = selfText;
		} else if (i == 0 && strcmp(components[0], "thread-self") == 0
			&& (!leaf || followLeaf)) {
			expanded[expandedCount++] = selfText;
			expanded[expandedCount++] = (char*)"task";
			expanded[expandedCount++] = tidText;
		} else if (i == 0 && strcmp(components[0], "mounts") == 0
			&& (!leaf || followLeaf)) {
			expanded[expandedCount++] = selfText;
			expanded[expandedCount++] = (char*)"mounts";
		} else
			expanded[expandedCount++] = components[i];
		if (expandedCount > 8)
			return false;
	}

	// Canonical path.
	strcpy(node->path, PROC_ROOT);
	for (int i = 0; i < expandedCount; i++) {
		if (strlcat(node->path, "/", sizeof(node->path)) >= sizeof(node->path)
			|| strlcat(node->path, expanded[i], sizeof(node->path))
				>= sizeof(node->path)) {
			return false;
		}
	}

	if (expandedCount == 0) {
		node->type = PROC_DIR;
		node->kind = KIND_ROOT;
		return true;
	}

	const char* first = expanded[0];
	if (expandedCount == 1) {
		if (strcmp(first, "self") == 0) {
			node->type = PROC_LINK;
			node->kind = KIND_LINK_SELF;
			return true;
		}
		if (strcmp(first, "thread-self") == 0) {
			node->type = PROC_LINK;
			node->kind = KIND_LINK_THREAD_SELF;
			return true;
		}
		if (strcmp(first, "mounts") == 0) {
			node->type = PROC_LINK;
			node->kind = KIND_LINK_MOUNTS;
			return true;
		}
		if (in_list(kRootFiles, first)) {
			node->type = PROC_FILE;
			node->kind = KIND_ROOT_FILE;
			strlcpy(node->name, first, sizeof(node->name));
			return true;
		}
	}

	if (strcmp(first, "sys") == 0) {
		char relative[kMaxProcPath] = "";
		for (int i = 1; i < expandedCount; i++) {
			if (i > 1)
				strlcat(relative, "/", sizeof(relative));
			strlcat(relative, expanded[i], sizeof(relative));
		}
		node->kind = KIND_SYS;
		strlcpy(node->name, relative, sizeof(node->name));
		if (relative[0] == '\0') {
			node->type = PROC_DIR;
			return true;
		}
		size_t length = strlen(relative);
		for (int i = 0; kSysTree[i] != NULL; i++) {
			const char* entry = kSysTree[i];
			size_t entryLength = strlen(entry);
			if (entry[entryLength - 1] == '/') {
				if (entryLength - 1 == length
					&& strncmp(entry, relative, length) == 0) {
					node->type = PROC_DIR;
					return true;
				}
			} else if (strcmp(entry, relative) == 0) {
				node->type = PROC_FILE;
				return true;
			}
		}
		return false;
	}

	int32 pid;
	if (!parse_id(first, &pid) || pid <= 0)
		return false;
	pid = renguin_pid_host(pid);
	if (pid <= 0 || !team_exists(pid))
		return false;
	node->pid = pid;

	if (expandedCount == 1) {
		node->type = PROC_DIR;
		node->kind = KIND_PID_DIR;
		return true;
	}

	const char* second = expanded[1];
	if (expandedCount == 2) {
		if (in_list(kPidFiles, second)) {
			node->type = PROC_FILE;
			node->kind = KIND_PID_FILE;
			strlcpy(node->name, second, sizeof(node->name));
			return true;
		}
		node->type = PROC_LINK;
		if (strcmp(second, "exe") == 0)
			node->kind = KIND_PID_EXE;
		else if (strcmp(second, "cwd") == 0)
			node->kind = KIND_PID_CWD;
		else if (strcmp(second, "root") == 0)
			node->kind = KIND_PID_ROOT;
		else {
			node->type = PROC_DIR;
			if (strcmp(second, "fd") == 0)
				node->kind = KIND_PID_FD_DIR;
			else if (strcmp(second, "fdinfo") == 0)
				node->kind = KIND_PID_FDINFO_DIR;
			else if (strcmp(second, "task") == 0)
				node->kind = KIND_PID_TASK_DIR;
			else if (strcmp(second, "ns") == 0)
				node->kind = KIND_PID_NS_DIR;
			else
				return false;
		}
		return true;
	}

	if ((strcmp(second, "fd") == 0 || strcmp(second, "fdinfo") == 0)
		&& expandedCount == 3) {
		int32 fd;
		if (!parse_id(expanded[2], &fd))
			return false;
		// Only our own descriptors can be checked cheaply; for other teams
		// the entry exists if the team lists it.
		if (pid == self) {
			struct stat st;
			if (vfs_read_stat(fd, NULL, false, &st, false) != B_OK)
				return false;
		} else {
			bool found = false;
			uint32 cookie = 0;
			fd_info info;
			while (_kern_get_next_fd_info(pid, &cookie, &info, sizeof(info))
					== B_OK) {
				if (info.number == fd) {
					found = true;
					break;
				}
			}
			if (!found)
				return false;
		}
		// R6: fdinfo/<fd> is a file (Chromium's sandbox chroot()s to
		// /proc/self/fdinfo/; Linux tools read it)
		bool info = strcmp(second, "fdinfo") == 0;
		node->type = info ? PROC_FILE : PROC_LINK;
		node->kind = info ? KIND_PID_FDINFO : KIND_PID_FD;
		node->fd = fd;
		return true;
	}

	// R2: the user namespace's link; R3a: the mount namespace's; R4: the
	// PID namespace's and pid_for_children
	if (strcmp(second, "ns") == 0 && expandedCount == 3) {
		if (strcmp(expanded[2], "user") != 0
			&& strcmp(expanded[2], "mnt") != 0
			&& strcmp(expanded[2], "pid") != 0
			&& strcmp(expanded[2], "pid_for_children") != 0
			&& renguin_simplens_kind(expanded[2]) < 0) {
			return false;
		}
		node->type = PROC_LINK;
		node->kind = KIND_PID_NS;
		strlcpy(node->name, expanded[2], sizeof(node->name));
		return true;
	}

	if (strcmp(second, "task") == 0) {
		int32 tid;
		if (!parse_id(expanded[2], &tid) || tid <= 0)
			return false;
		tid = renguin_pid_host(tid);
		if (tid <= 0 || !thread_in_team(pid, tid))
			return false;
		node->tid = tid;
		if (expandedCount == 3) {
			node->type = PROC_DIR;
			node->kind = KIND_TASK_DIR;
			return true;
		}
		if (expandedCount == 4 && in_list(kTaskFiles, expanded[3])) {
			node->type = PROC_FILE;
			node->kind = KIND_TASK_FILE;
			strlcpy(node->name, expanded[3], sizeof(node->name));
			return true;
		}
	}
	return false;
}


// #pragma mark - link targets


//! The Linux path of a team's executable.
static bool
team_executable(team_id pid, char* path, size_t size)
{
	// Our own team: the path renguin_load() recorded. Another team's data
	// can be freed under us (by an exec), so for others the registered
	// application image is used; Renguin registers one for Linux programs.
	if (pid == thread_get_current_thread()->team->id) {
		renguin_team* data = renguin_current_team();
		if (data != NULL && data->exe_path[0] != '\0') {
			strlcpy(path, data->exe_path, size);
			renguin_host_to_linux_path(path);
			return true;
		}
	}

	image_info info;
	int32 cookie = 0;
	while (get_next_image_info(pid, &cookie, &info) == B_OK) {
		if (info.type == B_APP_IMAGE) {
			strlcpy(path, info.name, size);
			renguin_host_to_linux_path(path);
			return true;
		}
	}
	return false;
}


/*!	A character device's path, found by looking in the device directories
	terminals live in. Haiku's file systems can't name an arbitrary node
	(only directories have a known parent), so this is a search.
*/
static bool
find_device_path(dev_t device, ino_t node, char* path, size_t size)
{
	static const char* const kDirectories[] = {
		"/dev/tt", "/dev/pt", "/dev", NULL
	};
	char buffer[sizeof(struct dirent) + B_FILE_NAME_LENGTH];
	for (int i = 0; kDirectories[i] != NULL; i++) {
		int dir = _kern_open_dir(-1, kDirectories[i]);
		if (dir < 0)
			continue;
		bool found = false;
		while (!found) {
			ssize_t count = _kern_read_dir(dir, (struct dirent*)buffer,
				sizeof(buffer), 1);
			if (count <= 0)
				break;
			struct dirent* entry = (struct dirent*)buffer;
			if (entry->d_ino != node || entry->d_dev != device)
				continue;
			snprintf(path, size, "%s/%s", kDirectories[i], entry->d_name);
			found = true;
		}
		_kern_close(dir);
		if (found)
			return true;
	}
	return false;
}


//! What readlink("/proc/<pid>/fd/<n>") says.
static void
describe_fd(team_id pid, int fd, char* path, size_t size)
{
	struct stat st;
	status_t status = B_ERROR;
	if (pid == thread_get_current_thread()->team->id) {
		if (content_names(fd, path, size, NULL, 0))
			return;
		// R5: a generated directory (/proc, /sys) inside a mount namespace:
		// its path there (bubblewrap finds its binds by this name)
		char procPath[kMaxProcPath];
		if (renguin_ns_active()
			&& proc_dir_for_fd(fd, procPath, sizeof(procPath))
			&& renguin_ns_proc_path(procPath, path, size) == B_OK) {
			return;
		}
		status = vfs_read_stat(fd, NULL, false, &st, false);
	} else {
		uint32 cookie = 0;
		fd_info info;
		while (_kern_get_next_fd_info(pid, &cookie, &info, sizeof(info))
				== B_OK) {
			if (info.number == fd) {
				status = vfs_stat_node_ref(info.device, info.node, &st);
				break;
			}
		}
	}
	if (status != B_OK) {
		strlcpy(path, "anon_inode:[unknown]", size);
		return;
	}

	if (S_ISDIR(st.st_mode) && renguin_ns_active()) {
		// R3a: the path inside the namespace
		struct vnode* vnode;
		if (vfs_get_vnode(st.st_dev, st.st_ino, true, &vnode) == B_OK) {
			status_t status = renguin_ns_vnode_path(vnode, path, size);
			vfs_put_vnode(vnode);
			if (status == B_OK)
				return;
		}
	}
	// R5: a file opened with O_PATH inside a mount namespace: the path the
	// open() resolved (renguin_install_kernel_fd_marked())
	if (!S_ISDIR(st.st_mode) && pid == thread_get_current_thread()->team->id
		&& renguin_ns_active() && renguin_ns_fd_path(fd, path, size)) {
		return;
	}
	if (S_ISDIR(st.st_mode)
		&& vfs_entry_ref_to_path(st.st_dev, st.st_ino, NULL, false, path,
			size) == B_OK) {
		renguin_host_to_linux_path(path);
		return;
	}
	if (S_ISFIFO(st.st_mode)) {
		snprintf(path, size, "pipe:[%" B_PRIdINO "]", st.st_ino);
		return;
	}
	if (S_ISSOCK(st.st_mode)) {
		snprintf(path, size, "socket:[%" B_PRIdINO "]", st.st_ino);
		return;
	}
	if (S_ISCHR(st.st_mode)
		&& find_device_path(st.st_dev, st.st_ino, path, size)) {
		// ttyname(): a pty slave is /dev/pts/<n> for Linux programs
		renguin_host_to_linux_device(path, size);
		return;
	}
	// A regular file: Haiku can't name it from the descriptor.
	snprintf(path, size, "anon_inode:[%" B_PRIdDEV ":%" B_PRIdINO "]",
		st.st_dev, st.st_ino);
}


static int64
link_target(const proc_node& node, char* target, size_t size)
{
	Thread* thread = thread_get_current_thread();
	switch (node.kind) {
		case KIND_LINK_SELF:
			snprintf(target, size, "%" B_PRId32,
				renguin_pid_view(thread->team->id));
			return 0;
		case KIND_LINK_THREAD_SELF:
			snprintf(target, size, "%" B_PRId32 "/task/%" B_PRId32,
				renguin_pid_view(thread->team->id), renguin_self_tid(thread));
			return 0;
		case KIND_LINK_MOUNTS:
			strlcpy(target, "self/mounts", size);
			return 0;
		case KIND_PID_EXE:
			// security review of R3a (section 4.3): inside a namespace,
			// another team's exe, cwd and root are EACCES until R7's
			// ptrace check (they would name its host paths)
			if (node.pid != thread->team->id && renguin_ns_active())
				return -LX_EACCES;
			return team_executable(node.pid, target, size) ? 0 : -LX_ENOENT;
		case KIND_PID_ROOT:
			if (node.pid != thread->team->id && renguin_ns_active())
				return -LX_EACCES;
			strlcpy(target, "/", size);
			return 0;
		case KIND_PID_CWD:
		{
			if (node.pid != thread->team->id)
				return -LX_EACCES;
			if (renguin_ns_active()) {
				// R3a: the path inside the namespace
				int64 length = renguin_ns_getcwd(target, size);
				return length < 0 ? length : 0;
			}
			dev_t device;
			ino_t inode;
			if (vfs_get_cwd(&device, &inode) != B_OK
				|| vfs_entry_ref_to_path(device, inode, NULL, false, target,
					size) != B_OK) {
				return -LX_ENOENT;
			}
			renguin_host_to_linux_path(target);
			return 0;
		}
		case KIND_PID_FD:
			describe_fd(node.pid, node.fd, target, size);
			return 0;
		case KIND_PID_NS:
			// R2: "user:[inode]", R3a: "mnt:[inode]", behind the ptrace
			// read check
			return renguin_userns_ns_link(node.pid, node.name, target, size);
		case KIND_SYSFS:
			return renguin_sysfs_readlink(node.path, target, size)
				? 0 : -LX_ENOENT;
		default:
			return -LX_EINVAL;
	}
}


// #pragma mark - content


static void
print_fixed(proc_buffer& out, bigtime_t micros)
{
	// seconds with two decimals, without floating point
	if (micros < 0)
		micros = 0;
	bigtime_t hundredths = micros / 10000;
	out.Printf("%" B_PRId64 ".%02" B_PRId64, hundredths / 100,
		hundredths % 100);
}


static void
cpuid(uint32 leaf, uint32 subleaf, uint32 regs[4])
{
	__asm__ volatile("cpuid"
		: "=a"(regs[0]), "=b"(regs[1]), "=c"(regs[2]), "=d"(regs[3])
		: "a"(leaf), "c"(subleaf));
}


struct cpu_flag {
	uint8		leaf;		// 1: leaf 1, 7: leaf 7, 0x81: 0x80000001
	uint8		reg;		// 1 ebx, 2 ecx, 3 edx
	uint8		bit;
	const char*	name;
};

static const cpu_flag kCPUFlags[] = {
	{ 1, 3, 0, "fpu" }, { 1, 3, 1, "vme" }, { 1, 3, 2, "de" },
	{ 1, 3, 3, "pse" }, { 1, 3, 4, "tsc" }, { 1, 3, 5, "msr" },
	{ 1, 3, 6, "pae" }, { 1, 3, 7, "mce" }, { 1, 3, 8, "cx8" },
	{ 1, 3, 9, "apic" }, { 1, 3, 11, "sep" }, { 1, 3, 12, "mtrr" },
	{ 1, 3, 13, "pge" }, { 1, 3, 14, "mca" }, { 1, 3, 15, "cmov" },
	{ 1, 3, 16, "pat" }, { 1, 3, 17, "pse36" }, { 1, 3, 19, "clflush" },
	{ 1, 3, 23, "mmx" }, { 1, 3, 24, "fxsr" }, { 1, 3, 25, "sse" },
	{ 1, 3, 26, "sse2" }, { 1, 3, 28, "ht" },
	{ 0x81, 3, 11, "syscall" }, { 0x81, 3, 20, "nx" },
	{ 0x81, 3, 27, "rdtscp" }, { 0x81, 3, 29, "lm" },
	{ 1, 2, 0, "pni" }, { 1, 2, 1, "pclmulqdq" }, { 1, 2, 9, "ssse3" },
	{ 1, 2, 12, "fma" }, { 1, 2, 13, "cx16" }, { 1, 2, 19, "sse4_1" },
	{ 1, 2, 20, "sse4_2" }, { 1, 2, 22, "movbe" }, { 1, 2, 23, "popcnt" },
	{ 1, 2, 25, "aes" }, { 1, 2, 26, "xsave" }, { 1, 2, 28, "avx" },
	{ 1, 2, 29, "f16c" }, { 1, 2, 30, "rdrand" }, { 1, 2, 31, "hypervisor" },
	{ 0x81, 2, 0, "lahf_lm" }, { 0x81, 2, 5, "abm" },
	{ 7, 1, 3, "bmi1" }, { 7, 1, 5, "avx2" }, { 7, 1, 8, "bmi2" },
	{ 7, 1, 9, "erms" }, { 7, 1, 16, "avx512f" }, { 7, 1, 17, "avx512dq" },
	{ 7, 1, 18, "rdseed" }, { 7, 1, 19, "adx" }, { 7, 1, 29, "sha_ni" },
	{ 7, 1, 30, "avx512bw" }, { 7, 1, 31, "avx512vl" },
};


static void
generate_cpuinfo(proc_buffer& out)
{
	uint32 regs[4];
	cpuid(0, 0, regs);
	uint32 maxLeaf = regs[0];
	char vendor[13];
	memcpy(vendor, &regs[1], 4);
	memcpy(vendor + 4, &regs[3], 4);
	memcpy(vendor + 8, &regs[2], 4);
	vendor[12] = '\0';

	uint32 leaf1[4] = {}, leaf7[4] = {}, ext1[4] = {};
	cpuid(1, 0, leaf1);
	if (maxLeaf >= 7)
		cpuid(7, 0, leaf7);
	cpuid(0x80000000, 0, regs);
	uint32 maxExtended = regs[0];
	if (maxExtended >= 0x80000001)
		cpuid(0x80000001, 0, ext1);

	char brand[49] = "";
	if (maxExtended >= 0x80000004) {
		for (uint32 i = 0; i < 3; i++) {
			cpuid(0x80000002 + i, 0, regs);
			memcpy(brand + i * 16, regs, 16);
		}
		brand[48] = '\0';
	}
	const char* model = brand;
	while (*model == ' ')
		model++;

	uint32 family = (leaf1[0] >> 8) & 0xf;
	uint32 modelNumber = (leaf1[0] >> 4) & 0xf;
	if (family == 0xf)
		family += (leaf1[0] >> 20) & 0xff;
	if (family == 0x6 || family >= 0xf)
		modelNumber += ((leaf1[0] >> 16) & 0xf) << 4;
	uint32 stepping = leaf1[0] & 0xf;

	char flags[640] = "";
	for (size_t i = 0; i < B_COUNT_OF(kCPUFlags); i++) {
		const cpu_flag& flag = kCPUFlags[i];
		const uint32* source = flag.leaf == 1 ? leaf1
			: flag.leaf == 7 ? leaf7 : ext1;
		if ((source[flag.reg] & (1u << flag.bit)) == 0)
			continue;
		if (flags[0] != '\0')
			strlcat(flags, " ", sizeof(flags));
		strlcat(flags, flag.name, sizeof(flags));
	}

	int32 cpuCount = smp_get_num_cpus();
	cpu_info* infos = (cpu_info*)calloc(cpuCount, sizeof(cpu_info));
	if (infos != NULL)
		get_cpu_info(0, cpuCount, infos);

	for (int32 i = 0; i < cpuCount; i++) {
		uint64 mhz = infos != NULL ? infos[i].current_frequency / 1000000 : 0;
		out.Printf("processor\t: %" B_PRId32 "\n"
			"vendor_id\t: %s\n"
			"cpu family\t: %" B_PRIu32 "\n"
			"model\t\t: %" B_PRIu32 "\n"
			"model name\t: %s\n"
			"stepping\t: %" B_PRIu32 "\n"
			"cpu MHz\t\t: %" B_PRIu64 ".000\n"
			"physical id\t: 0\n"
			"siblings\t: %" B_PRId32 "\n"
			"core id\t\t: %" B_PRId32 "\n"
			"cpu cores\t: %" B_PRId32 "\n"
			"fpu\t\t: yes\n"
			"fpu_exception\t: yes\n"
			"cpuid level\t: %" B_PRIu32 "\n"
			"wp\t\t: yes\n"
			"flags\t\t: %s\n"
			"bogomips\t: %" B_PRIu64 ".00\n"
			"clflush size\t: 64\n"
			"cache_alignment\t: 64\n"
			"address sizes\t: 48 bits physical, 48 bits virtual\n"
			"power management:\n\n",
			i, vendor, family, modelNumber, model[0] != '\0' ? model : vendor,
			stepping, mhz, cpuCount, i, cpuCount, maxLeaf, flags, mhz * 2);
	}
	free(infos);
}


static void
generate_meminfo(proc_buffer& out)
{
	system_info info;
	get_system_info(&info);
	uint64 pageKB = B_PAGE_SIZE / 1024;
	uint64 total = info.max_pages * pageKB;
	uint64 free = info.free_memory / 1024;
	uint64 cached = info.cached_pages * pageKB;
	uint64 available = min_c(total, free + cached);
	uint64 swapTotal = info.max_swap_pages * pageKB;
	uint64 swapFree = info.free_swap_pages * pageKB;
	out.Printf("MemTotal:       %8" B_PRIu64 " kB\n"
		"MemFree:        %8" B_PRIu64 " kB\n"
		"MemAvailable:   %8" B_PRIu64 " kB\n"
		"Buffers:        %8" B_PRIu64 " kB\n"
		"Cached:         %8" B_PRIu64 " kB\n"
		"SwapCached:            0 kB\n"
		"Active:                0 kB\n"
		"Inactive:              0 kB\n"
		"SwapTotal:      %8" B_PRIu64 " kB\n"
		"SwapFree:       %8" B_PRIu64 " kB\n"
		"Dirty:                 0 kB\n"
		"Shmem:                 0 kB\n"
		"Slab:                  0 kB\n"
		"SReclaimable:          0 kB\n"
		"CommitLimit:    %8" B_PRIu64 " kB\n"
		"Committed_AS:   %8" B_PRIu64 " kB\n"
		"VmallocTotal:   34359738367 kB\n"
		"HugePages_Total:       0\n"
		"HugePages_Free:        0\n"
		"Hugepagesize:       2048 kB\n",
		total, free, available, info.block_cache_pages * pageKB, cached,
		swapTotal, swapFree, total + swapTotal,
		info.needed_memory / 1024);
}


static bigtime_t
idle_time(int32 cpuCount, bigtime_t uptime, bigtime_t* _active)
{
	bigtime_t active = 0;
	cpu_info* infos = (cpu_info*)calloc(cpuCount, sizeof(cpu_info));
	if (infos != NULL && get_cpu_info(0, cpuCount, infos) == B_OK) {
		for (int32 i = 0; i < cpuCount; i++)
			active += infos[i].active_time;
	}
	free(infos);
	if (_active != NULL)
		*_active = active;
	return max_c(uptime * cpuCount - active, (bigtime_t)0);
}


static void
generate_stat(proc_buffer& out)
{
	int32 cpuCount = smp_get_num_cpus();
	bigtime_t uptime = system_time();
	cpu_info* infos = (cpu_info*)calloc(cpuCount, sizeof(cpu_info));
	if (infos == NULL || get_cpu_info(0, cpuCount, infos) != B_OK) {
		free(infos);
		infos = NULL;
	}

	// USER_HZ (100) ticks; Haiku only knows busy and idle time per CPU,
	// which is shown as "user" and "idle".
	bigtime_t totalActive = 0;
	for (int32 i = 0; infos != NULL && i < cpuCount; i++)
		totalActive += infos[i].active_time;
	bigtime_t totalIdle = max_c(uptime * cpuCount - totalActive,
		(bigtime_t)0);
	out.Printf("cpu  %" B_PRId64 " 0 0 %" B_PRId64 " 0 0 0 0 0 0\n",
		totalActive / 10000, totalIdle / 10000);
	for (int32 i = 0; i < cpuCount; i++) {
		bigtime_t active = infos != NULL ? infos[i].active_time : 0;
		bigtime_t idle = max_c(uptime - active, (bigtime_t)0);
		out.Printf("cpu%" B_PRId32 " %" B_PRId64 " 0 0 %" B_PRId64
			" 0 0 0 0 0 0\n", i, active / 10000, idle / 10000);
	}
	free(infos);

	system_info info;
	get_system_info(&info);
	out.Printf("intr 0\nctxt 0\nbtime %" B_PRId64 "\nprocesses %" B_PRIu32
		"\nprocs_running 1\nprocs_blocked 0\nsoftirq 0\n",
		info.boot_time / 1000000, info.used_teams);
}


//! Linux's escaping of mount table fields (seq_escape: space, tab,
//! newline, backslash as octal). Haiku volumes are often named with spaces.
static void
escape_field(const char* in, char* out, size_t outSize)
{
	size_t length = 0;
	for (; *in != '\0' && length + 5 < outSize; in++) {
		if (*in == ' ' || *in == '\t' || *in == '\n' || *in == '\\') {
			snprintf(out + length, 5, "\\%03o", (uint8)*in);
			length += 4;
		} else
			out[length++] = *in;
	}
	out[length] = '\0';
}


/*!	Volumes as /proc/mounts and mountinfo show them. The Linux root comes
	first, as "/", on the volume it lives on; then every Haiku volume at its
	Haiku mount point (paths outside the Linux root resolve to Haiku's own).
*/
/*!	R3a: a team in a mount namespace sees its table (mountns.cpp); the
	first table lists the Linux root and Haiku's volumes.
*/
static bool
generate_namespace_mounts(proc_buffer& out, team_id pid, bool mountinfo)
{
	for (size_t size = 4096; size <= kMaxContent; size *= 4) {
		char* text = (char*)malloc(size);
		if (text == NULL) {
			out.failed = true;
			return true;
		}
		size_t used;
		if (!renguin_mntns_generate(pid, text, size, &used, mountinfo)) {
			free(text);
			return false;
		}
		if (used < size) {
			out.Append(text, used);
			free(text);
			return true;
		}
		free(text);
	}
	out.failed = true;
	return true;
}


static void
generate_mounts(proc_buffer& out, team_id pid, bool mountinfo)
{
	if (generate_namespace_mounts(out, pid, mountinfo))
		return;

	// mount point, escaped mount point, escaped source
	char* buffers = (char*)malloc(B_PATH_NAME_LENGTH * 6);
	if (buffers == NULL) {
		out.failed = true;
		return;
	}
	MemoryDeleter buffersDeleter(buffers);
	char* mountPoint = buffers;
	char* escapedPoint = buffers + B_PATH_NAME_LENGTH;
	char* escapedSource = buffers + B_PATH_NAME_LENGTH * 5;
	const size_t escapedPointSize = B_PATH_NAME_LENGTH * 4;
	fs_info* info = (fs_info*)malloc(sizeof(fs_info));
	if (info == NULL) {
		out.failed = true;
		return;
	}
	MemoryDeleter infoDeleter(info);

	struct stat rootStat;
	bool haveRoot = vfs_read_stat(-1, RENGUIN_LINUX_ROOT, true, &rootStat,
		true) == B_OK;

	// Mount IDs (batch 14, review of PR #40): a volume's is its dev_t + 1,
	// as statx() reports it (fsops.cpp), /proc's is PROC_DEVICE + 1. The
	// Linux root shares its volume's dev_t, so its line takes 1, which no
	// volume has: Haiku numbers volumes from 1 (vfs.cpp, sNextMountID), so
	// theirs start at 2. Files in the root report their volume's ID: in
	// Haiku they are on that mount.
	if (haveRoot && _kern_read_fs_info(rootStat.st_dev, info) == B_OK) {
		escape_field(info->device_name[0] != '\0'
			? info->device_name : info->fsh_name, escapedSource,
			B_PATH_NAME_LENGTH);
		if (mountinfo) {
			out.Printf("1 0 0:%" B_PRIdDEV " / / rw - %s %s rw\n",
				info->dev, info->fsh_name, escapedSource);
		} else
			out.Printf("%s / %s rw 0 0\n", escapedSource, info->fsh_name);
	}

	int32 cookie = 0;
	dev_t device;
	while ((device = _kern_next_device(&cookie)) >= 0) {
		if (_kern_read_fs_info(device, info) != B_OK)
			continue;

		dev_t mountPointDevice;
		ino_t mountPointNode;
		if (vfs_get_mount_point(device, &mountPointDevice, &mountPointNode)
				!= B_OK
			|| vfs_entry_ref_to_path(mountPointDevice, mountPointNode, NULL,
				true, mountPoint, B_PATH_NAME_LENGTH) != B_OK) {
			strcpy(mountPoint, "/");
			if (haveRoot)
				continue;		// "/" is the Linux root, listed above
		}

		escape_field(mountPoint, escapedPoint, escapedPointSize);
		escape_field(info->device_name[0] != '\0'
			? info->device_name : info->fsh_name, escapedSource,
			B_PATH_NAME_LENGTH);
		const char* options
			= (info->flags & B_FS_IS_READONLY) != 0 ? "ro" : "rw";
		if (mountinfo) {
			out.Printf("%" B_PRId64 " 1 0:%" B_PRIdDEV " / %s %s - %s %s %s\n",
				(int64)device + 1, device, escapedPoint, options,
				info->fsh_name, escapedSource, options);
		} else {
			out.Printf("%s %s %s %s 0 0\n", escapedSource, escapedPoint,
				info->fsh_name, options);
		}
	}
	if (mountinfo) {
		out.Printf("%" B_PRId64 " 1 0:%d / /proc rw - proc proc rw\n",
			(int64)PROC_DEVICE + 1, (int)PROC_DEVICE);
	} else
		out.Printf("proc /proc proc rw 0 0\n");
}


static const char*
comm_from_args(const char* args, char* comm, size_t size)
{
	// argv[0]'s base name, up to 15 characters (Linux's TASK_COMM_LEN - 1)
	char first[64];
	strlcpy(first, args, sizeof(first));
	char* space = strchr(first, ' ');
	if (space != NULL)
		*space = '\0';
	const char* base = strrchr(first, '/');
	base = base != NULL ? base + 1 : first;
	strlcpy(comm, base, min_c(size, (size_t)16));
	return comm;
}


static void
team_memory(team_id pid, uint64* _virtual, uint64* _resident)
{
	uint64 virtualSize = 0, resident = 0;
	area_info area;
	ssize_t cookie = 0;
	while (get_next_area_info(pid, &cookie, &area) == B_OK) {
		virtualSize += area.size;
		resident += area.ram_size;
	}
	*_virtual = virtualSize;
	*_resident = resident;
}


static void
generate_pid_stat(proc_buffer& out, team_id pid, thread_id tid)
{
	team_info info;
	if (get_team_info(pid, &info) != B_OK)
		return;
	char comm[16];
	if (tid > 0) {
		thread_info threadInfo;
		if (get_thread_info(tid, &threadInfo) == B_OK)
			strlcpy(comm, threadInfo.name, sizeof(comm));
		else
			comm_from_args(info.args, comm, sizeof(comm));
	} else
		comm_from_args(info.args, comm, sizeof(comm));

	team_usage_info usage = {};
	get_team_usage_info(pid, B_TEAM_USAGE_SELF, &usage);
	team_usage_info children = {};
	get_team_usage_info(pid, B_TEAM_USAGE_CHILDREN, &children);
	uint64 virtualSize, resident;
	team_memory(pid, &virtualSize, &resident);

	system_info system;
	get_system_info(&system);
	bigtime_t start = info.start_time - system.boot_time;
	if (start < 0)
		start = 0;
	char state = pid == thread_get_current_thread()->team->id ? 'R' : 'S';

	renguin_team* data = NULL;
	addr_t argStart = 0, argEnd = 0, envStart = 0, envEnd = 0;
	if (pid == thread_get_current_thread()->team->id) {
		data = renguin_current_team();
		if (data != NULL) {
			argStart = data->arg_start;
			argEnd = data->arg_end;
			envStart = data->env_start;
			envEnd = data->env_end;
		}
	}

	out.Printf("%" B_PRId32 " (%s) %c %" B_PRId32 " %" B_PRId32 " %" B_PRId32
		" 0 -1 4194304 0 0 0 0 %" B_PRId64 " %" B_PRId64 " %" B_PRId64 " %"
		B_PRId64 " 20 0 %" B_PRId32 " 0 %" B_PRId64 " %" B_PRIu64 " %"
		B_PRIu64 " 18446744073709551615 0 0 0 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0"
		" 0 0 0 0 %" B_PRIuADDR " %" B_PRIuADDR " %" B_PRIuADDR " %" B_PRIuADDR
		" 0\n",
		renguin_pid_view(tid > 0 ? tid : pid), comm, state,
		renguin_pid_view(info.parent), renguin_pid_view(info.group_id),
		renguin_pid_view(info.session_id), usage.user_time / 10000,
		usage.kernel_time / 10000,
		children.user_time / 10000, children.kernel_time / 10000,
		info.thread_count, start / 10000, virtualSize,
		resident / B_PAGE_SIZE, argStart, argEnd, envStart, envEnd);
}


#define LX_CAP_SYS_RESOURCE		24
#define LX_OOM_SCORE_ADJ_MIN	-1000
#define LX_OOM_SCORE_ADJ_MAX	1000


//! R19: a team's oom_score_adj (0 for a native team or one between
//! programs), read under its lock as renguin_team_released() expects.
static int32
team_oom_score_adj(team_id pid)
{
	Team* team = Team::Get(pid);
	if (team == NULL)
		return 0;
	BReference<Team> teamReference(team, true);
	TeamLocker teamLocker(team);
	const renguin_team* data = (const renguin_team*)team->personality_data;
	return data != NULL ? data->oom_score_adj : 0;
}


/*!	R19: a write to /proc/<pid>/oom_score_adj, parsed as Linux's
	oom_score_adj_write() does: an integer with optional surrounding white
	space, -1000 to 1000 (EINVAL otherwise); a value below the team's
	oom_score_adj_min (0 until a privileged write) needs CAP_SYS_RESOURCE
	(EACCES), and a privileged write also sets that bound (Linux's
	__set_oom_adj()). A native team has no
	value to set (ESRCH, as for a team that is gone). Haiku has no OOM
	killer that reads it: programs (LTP, systemd, Chromium) read back what
	they wrote.
*/
static status_t
set_team_oom_score_adj(team_id pid, const char* text, size_t length)
{
	char buffer[24];
	if (length == 0 || length >= sizeof(buffer))
		return EINVAL;
	memcpy(buffer, text, length);
	buffer[length] = '\0';
	char* start = buffer;
	while (*start == ' ' || *start == '\t' || *start == '\n')
		start++;
	char* end;
	long value = strtol(start, &end, 10);
	if (end == start)
		return EINVAL;
	while (*end == ' ' || *end == '\t' || *end == '\n')
		end++;
	if (*end != '\0' || value < LX_OOM_SCORE_ADJ_MIN
		|| value > LX_OOM_SCORE_ADJ_MAX) {
		return EINVAL;
	}

	Team* team = Team::Get(pid);
	if (team == NULL)
		return ESRCH;
	BReference<Team> teamReference(team, true);
	bool capable = renguin_capable(LX_CAP_SYS_RESOURCE);
	TeamLocker teamLocker(team);
	renguin_team* data = (renguin_team*)team->personality_data;
	if (data == NULL)
		return ESRCH;
	if (value < data->oom_score_adj_min && !capable)
		return EACCES;
	data->oom_score_adj = (int32)value;
	if (capable)
		data->oom_score_adj_min = (int32)value;
	return B_OK;
}


static void
generate_pid_status(proc_buffer& out, team_id pid, thread_id tid)
{
	team_info info;
	if (get_team_info(pid, &info) != B_OK)
		return;
	char comm[16];
	comm_from_args(info.args, comm, sizeof(comm));
	if (tid > 0) {
		thread_info threadInfo;
		if (get_thread_info(tid, &threadInfo) == B_OK)
			strlcpy(comm, threadInfo.name, sizeof(comm));
	}
	uint64 virtualSize, resident;
	team_memory(pid, &virtualSize, &resident);
	bool self = pid == thread_get_current_thread()->team->id;

	out.Printf("Name:\t%s\n"
		"Umask:\t%04" B_PRIo32 "\n"
		"State:\t%s\n"
		"Tgid:\t%" B_PRId32 "\n"
		"Ngid:\t0\n"
		"Pid:\t%" B_PRId32 "\n"
		"PPid:\t%" B_PRId32 "\n"
		"TracerPid:\t0\n"
		"Uid:\t%u\t%u\t%u\t%u\n"
		"Gid:\t%u\t%u\t%u\t%u\n"
		"FDSize:\t64\n"
		"Groups:\t\n"
		"VmPeak:\t%8" B_PRIu64 " kB\n"
		"VmSize:\t%8" B_PRIu64 " kB\n"
		"VmRSS:\t%8" B_PRIu64 " kB\n"
		"Threads:\t%" B_PRId32 "\n"
		"SigQ:\t0/0\n"
		"SigPnd:\t0000000000000000\n"
		"ShdPnd:\t0000000000000000\n",
		comm, self ? renguin_current_umask() : 022,
		self ? "R (running)" : "S (sleeping)", renguin_pid_view(pid),
		renguin_pid_view(tid > 0 ? tid : pid), renguin_pid_view(info.parent),
		(unsigned)renguin_linux_id(info.real_uid),
		(unsigned)renguin_linux_id(info.uid),
		(unsigned)renguin_linux_id(info.uid),
		(unsigned)renguin_linux_id(info.uid),
		(unsigned)renguin_linux_gid(info.real_gid),
		(unsigned)renguin_linux_gid(info.gid),
		(unsigned)renguin_linux_gid(info.gid),
		(unsigned)renguin_linux_gid(info.gid),
		virtualSize / 1024, virtualSize / 1024, resident / 1024,
		info.thread_count);
	// batch 17 (R1a): no_new_privs and the seccomp mode, in Linux's place
	// (task_seccomp(), after the capability lines): the thread's for
	// task/<tid>/status, the main thread's for <pid>/status, as Linux
	// shows the thread group leader's there. Only for the reader's own
	// team (seccomp.cpp, renguin_thread_confinement()). R1b:
	// Seccomp_filters is the length of the thread's filter chain (Linux's
	// seccomp.filter_count).
	renguin_confinement confinement;
	uint32 filterCount;
	if (renguin_thread_confinement(pid, tid, &confinement, &filterCount)) {
		out.Printf("NoNewPrivs:\t%d\n"
			"Seccomp:\t%d\n"
			"Seccomp_filters:\t%" B_PRIu32 "\n",
			confinement.no_new_privs ? 1 : 0, confinement.seccomp_mode,
			filterCount);
	}
	out.Printf("Cpus_allowed_list:\t0-%" B_PRId32 "\n"
		"voluntary_ctxt_switches:\t0\n"
		"nonvoluntary_ctxt_switches:\t0\n",
		smp_get_num_cpus() - 1);
	// batch 14: Renga's own line (Linux programs read status by key): the
	// chroot() roots waiting for an exec, system-wide. libc-chroot checks
	// that execs of native programs leave none behind.
	if (self)
		out.Printf("RengaExecRoots:\t%" B_PRId32 "\n",
			renguin_exec_root_count());
}


/*!	/proc/<pid>/maps from the team's areas, in address order. glibc's
	pthread_getattr_np() reads it to find the main thread's stack.
*/
struct map_image {
	addr_t		textStart, textEnd, dataStart, dataEnd;
	addr_t		bias;
	dev_t		device;
	ino_t		node;
	char		path[B_PATH_NAME_LENGTH];
};

struct map_image_list {
	map_image*	images;
	int32		count;
	int32		capacity;
};


//! image_iterate_through_team_images() callback: images with a file path.
static bool
collect_map_image(struct image* image, void* cookie)
{
	map_image_list* list = (map_image_list*)cookie;
	const image_info& info = image->info.basic_info;
	if (info.name[0] != '/' || list->count >= list->capacity)
		return list->count >= list->capacity;
	map_image& entry = list->images[list->count++];
	entry.textStart = (addr_t)info.text;
	entry.textEnd = entry.textStart + info.text_size;
	entry.dataStart = (addr_t)info.data;
	entry.dataEnd = entry.dataStart + info.data_size;
	entry.bias = (addr_t)image->info.text_delta;
	entry.device = info.device;
	entry.node = info.node;
	strlcpy(entry.path, info.name, sizeof(entry.path));
	return false;
}


static void
generate_maps(proc_buffer& out, team_id pid)
{
	const int32 kMaxAreas = 4096;
	area_info* areas = (area_info*)malloc(sizeof(area_info) * 64);
	int32 capacity = 64, count = 0;
	if (areas == NULL)
		return;
	area_info info;
	ssize_t cookie = 0;
	while (count < kMaxAreas && get_next_area_info(pid, &cookie, &info)
			== B_OK) {
		if (count == capacity) {
			area_info* bigger = (area_info*)realloc(areas,
				sizeof(area_info) * capacity * 2);
			if (bigger == NULL)
				break;
			areas = bigger;
			capacity *= 2;
		}
		areas[count++] = info;
	}
	// insertion sort by address (lists are short)
	for (int32 i = 1; i < count; i++) {
		area_info current = areas[i];
		int32 j = i - 1;
		while (j >= 0 && (addr_t)areas[j].address > (addr_t)current.address) {
			areas[j + 1] = areas[j];
			j--;
		}
		areas[j + 1] = current;
	}

	renguin_team* data = pid == thread_get_current_thread()->team->id
		? renguin_current_team() : NULL;

	// The team's images (Linux ELF images Renguin registered, or a native
	// team's), for the path, device, inode and offset columns.
	const int32 kMaxImages = 512;
	map_image* images = (map_image*)malloc(sizeof(map_image) * kMaxImages);
	map_image_list imageList = { images, 0, images != NULL ? kMaxImages : 0 };
	if (images != NULL)
		image_iterate_through_team_images(pid, &collect_map_image, &imageList);

	for (int32 i = 0; i < count; i++) {
		const area_info& area = areas[i];
		addr_t start = (addr_t)area.address;
		const char* name = area.name;
		if (data != NULL && start == data->brk_start)
			name = "[heap]";
		uint64 offset = 0, inode = 0;
		uint32 device = 0;
		for (int32 j = 0; j < imageList.count; j++) {
			const map_image& image = imageList.images[j];
			if ((start >= image.textStart && start < image.textEnd)
				|| (start >= image.dataStart && start < image.dataEnd)) {
				// Linux's offset is the file offset; for ELF segments that
				// is (to the page) the virtual address, address - bias.
				// Symbolizers compute the load base as start - offset.
				name = image.path;
				offset = start - image.bias;
				device = (uint32)image.device;
				inode = (uint64)image.node;
				break;
			}
		}
		char line[128];
		int length = snprintf(line, sizeof(line), "%012" B_PRIxADDR "-%012"
			B_PRIxADDR " %c%c%cp %08" B_PRIx64 " %02" B_PRIx32 ":%02" B_PRIx32
			" %" B_PRIu64, start, start + area.size,
			(area.protection & B_READ_AREA) != 0 ? 'r' : '-',
			(area.protection & B_WRITE_AREA) != 0 ? 'w' : '-',
			(area.protection & B_EXECUTE_AREA) != 0 ? 'x' : '-', offset,
			(device >> 8) & 0xff, device & 0xff, inode);
		// Linux pads the path to column 73.
		int padding = length < 73 ? 73 - length : 1;
		out.Printf("%s%*s%s\n", line, padding, "", name);
	}
	free(images);
	free(areas);
}


//! cmdline/environ: our own from memory, others' from what Haiku keeps.
static void
generate_strings(proc_buffer& out, team_id pid, bool environment)
{
	if (pid == thread_get_current_thread()->team->id) {
		renguin_team* data = renguin_current_team();
		addr_t start = data != NULL
			? (environment ? data->env_start : data->arg_start) : 0;
		addr_t end = data != NULL
			? (environment ? data->env_end : data->arg_end) : 0;
		if (start != 0 && end > start && end - start <= kMaxContent) {
			size_t length = end - start;
			char* copy = (char*)malloc(length);
			if (copy != NULL
				&& renguin_copy_in(copy, start, length) == B_OK) {
				out.Append(copy, length);
			}
			free(copy);
			return;
		}
	}
	if (environment)
		return;
	team_info info;
	if (get_team_info(pid, &info) != B_OK)
		return;
	// Haiku keeps the arguments joined by spaces (and shortened).
	size_t length = strnlen(info.args, sizeof(info.args));
	for (size_t i = 0; i < length; i++) {
		if (info.args[i] == ' ')
			info.args[i] = '\0';
	}
	out.Append(info.args, length);
	out.Append("", 1);
}


static void
random_uuid(char* text)
{
	uint8 bytes[16];
	for (size_t i = 0; i < sizeof(bytes); i++)
		bytes[i] = (uint8)secure_random_value();
	bytes[6] = (bytes[6] & 0x0f) | 0x40;	// version 4
	bytes[8] = (bytes[8] & 0x3f) | 0x80;	// RFC 4122 variant
	sprintf(text, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-"
		"%02x%02x%02x%02x%02x%02x", bytes[0], bytes[1], bytes[2], bytes[3],
		bytes[4], bytes[5], bytes[6], bytes[7], bytes[8], bytes[9], bytes[10],
		bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]);
}


static void
generate_sys(proc_buffer& out, const char* name)
{
	if (strcmp(name, "kernel/osrelease") == 0)
		out.Printf("%s\n", RENGUIN_LINUX_RELEASE);
	else if (strcmp(name, "kernel/ostype") == 0)
		out.Printf("Linux\n");
	else if (strcmp(name, "kernel/hostname") == 0
		|| strcmp(name, "kernel/domainname") == 0) {
		// R4 PR B: the reader's UTS namespace's
		char hostname[65], domainname[65];
		renguin_uts_names(hostname, sizeof(hostname), domainname,
			sizeof(domainname));
		out.Printf("%s\n", strcmp(name, "kernel/hostname") == 0 ? hostname
			: domainname);
	}
	else if (strcmp(name, "kernel/version") == 0)
		out.Printf("%s\n", RENGUIN_LINUX_VERSION);
	else if (strcmp(name, "kernel/yama/ptrace_scope") == 0) {
		// R7: Yama's ptrace_scope, from the switch "ptrace_restricted"
		// (Renguin Manager); set there, not here
		out.Printf("%d\n", renguin_ptrace_restricted() ? 1 : 0);
	} else if (strcmp(name, "kernel/pid_max") == 0)
		out.Printf("4194304\n");
	else if (strcmp(name, "kernel/threads-max") == 0) {
		system_info info;
		get_system_info(&info);
		out.Printf("%" B_PRIu32 "\n", info.max_threads);
	} else if (strcmp(name, "kernel/ngroups_max") == 0)
		out.Printf("65536\n");
	else if (strcmp(name, "kernel/cap_last_cap") == 0)
		out.Printf("40\n");
	else if (strcmp(name, "kernel/overflowuid") == 0
		|| strcmp(name, "kernel/overflowgid") == 0) {
		// R5: the ID unmapped IDs show as in a user namespace (Linux's
		// default; bubblewrap reads both before it makes one)
		out.Printf("65534\n");
	} else if (strcmp(name, "user/max_user_namespaces") == 0) {
		// R5: the caller's user namespace's (userns.cpp)
		out.Printf("%" B_PRId32 "\n", renguin_userns_max_namespaces());
	} else if (strncmp(name, "user/max_", 9) == 0) {
		// R5: the system-wide limit of each other namespace kind
		// (pidns.cpp, mountns.cpp, simplens.cpp: 16384 each)
		out.Printf("16384\n");
	}
	else if (strcmp(name, "kernel/random/uuid") == 0) {
		char uuid[37];
		random_uuid(uuid);
		out.Printf("%s\n", uuid);
	} else if (strcmp(name, "kernel/random/boot_id") == 0)
		out.Printf("%s\n", sBootID);
	else if (strcmp(name, "kernel/random/entropy_avail") == 0)
		out.Printf("256\n");
	else if (strcmp(name, "vm/overcommit_memory") == 0)
		out.Printf("0\n");
	else if (strcmp(name, "vm/max_map_count") == 0)
		out.Printf("65530\n");
	else if (strcmp(name, "fs/file-max") == 0)
		out.Printf("9223372036854775807\n");
	else if (strcmp(name, "fs/nr_open") == 0)
		out.Printf("1048576\n");
	else if (strcmp(name, "fs/inotify/max_user_watches") == 0) {
		// Renga's limit is per inotify instance (kMaxWatchesPerInstance
		// in kernel/events/inotify.cpp), Linux's per user; programs with
		// one instance (Chromium) see the same number.
		out.Printf("8192\n");
	} else if (strcmp(name, "fs/inotify/max_queued_events") == 0)
		out.Printf("16384\n");
}


/*!	R6: /proc/<pid>/fdinfo/<fd> (Linux's seq_show() in fs/proc/fd.c):
	the position, the open flags (Linux's octal O_* bits, O_CLOEXEC
	included) and the inode. **Deviations:** no "mnt_id:" line (Renguin's
	mount IDs belong to a namespace's table, not to the open file), and
	another team's position reads as 0 (Haiku does not give it).
*/
static void
generate_fdinfo(proc_buffer& out, team_id pid, int fd)
{
	off_t position = 0;
	int haikuFlags = -1;
	bool closeOnExec = false;
	ino_t inode = 0;
	if (pid == thread_get_current_thread()->team->id) {
		off_t at = _user_seek(fd, 0, SEEK_CUR);
		if (at >= 0)
			position = at;
		haikuFlags = _user_fcntl(fd, F_GETFL, 0);
		closeOnExec = _user_fcntl(fd, F_GETFD, 0) > 0;
		struct stat st;
		if (vfs_read_stat(fd, NULL, false, &st, false) == B_OK)
			inode = st.st_ino;
	} else {
		uint32 cookie = 0;
		fd_info info;
		while (_kern_get_next_fd_info(pid, &cookie, &info, sizeof(info))
				== B_OK) {
			if (info.number == fd) {
				haikuFlags = info.open_mode;
				inode = info.node;
				break;
			}
		}
	}
	if (haikuFlags < 0)
		haikuFlags = 0;
	uint32 flags = haikuFlags & O_ACCMODE;		// the same values on Linux
	if ((haikuFlags & O_APPEND) != 0)
		flags |= LX_O_APPEND;
	if ((haikuFlags & O_NONBLOCK) != 0)
		flags |= LX_O_NONBLOCK;
	if (closeOnExec)
		flags |= LX_O_CLOEXEC;
	out.Printf("pos:\t%" B_PRIdOFF "\nflags:\t0%" B_PRIo32 "\nino:\t%"
		B_PRIdINO "\n", position, flags, inode);
}


static void
generate(const proc_node& node, proc_buffer& out)
{
	switch (node.kind) {
		case KIND_ROOT_FILE:
		{
			const char* name = node.name;
			if (strcmp(name, "cpuinfo") == 0)
				generate_cpuinfo(out);
			else if (strcmp(name, "meminfo") == 0)
				generate_meminfo(out);
			else if (strcmp(name, "uptime") == 0) {
				bigtime_t uptime = system_time();
				int32 cpus = smp_get_num_cpus();
				print_fixed(out, uptime);
				out.Printf(" ");
				print_fixed(out, idle_time(cpus, uptime, NULL));
				out.Printf("\n");
			} else if (strcmp(name, "loadavg") == 0) {
				system_info info;
				get_system_info(&info);
				out.Printf("0.00 0.00 0.00 1/%" B_PRIu32 " %" B_PRId32 "\n",
					info.used_threads, thread_get_current_thread()->team->id);
			} else if (strcmp(name, "stat") == 0)
				generate_stat(out);
			else if (strcmp(name, "version") == 0) {
				out.Printf("Linux version %s (renguin@haiku) (Haiku kernel) "
					"%s\n", RENGUIN_LINUX_RELEASE, RENGUIN_LINUX_VERSION);
			} else if (strcmp(name, "filesystems") == 0) {
				out.Printf("nodev\tproc\nnodev\tdevfs\nnodev\trootfs\n"
					"nodev\tpackagefs\n\tbfs\n\tfat\n\text2\n\tiso9660\n"
					"\tntfs\n\tudf\n");
			} else if (strcmp(name, "cmdline") == 0)
				out.Printf("BOOT_IMAGE=haiku\n");
			else if (strcmp(name, "swaps") == 0) {
				out.Printf("Filename\t\t\t\tType\t\tSize\t\tUsed\t\t"
					"Priority\n");
			}
			break;
		}
		case KIND_SYS:
			generate_sys(out, node.name);
			break;
		case KIND_SYSFS:
		{
			// R8: an attribute, at most a page as on Linux
			char* page = (char*)malloc(RENGUIN_SYSFS_ATTR_MAX);
			if (page == NULL) {
				out.failed = true;
				break;
			}
			ssize_t length = renguin_sysfs_read(node.path, page,
				RENGUIN_SYSFS_ATTR_MAX);
			if (length > 0)
				out.Append(page, length);
			free(page);
			break;
		}
		case KIND_PID_FILE:
		case KIND_TASK_FILE:
		{
			const char* name = node.name;
			thread_id tid = node.kind == KIND_TASK_FILE ? node.tid : -1;
			if (strcmp(name, "stat") == 0)
				generate_pid_stat(out, node.pid, tid);
			else if (strcmp(name, "status") == 0)
				generate_pid_status(out, node.pid, tid);
			else if (strcmp(name, "statm") == 0) {
				uint64 virtualSize, resident;
				team_memory(node.pid, &virtualSize, &resident);
				out.Printf("%" B_PRIu64 " %" B_PRIu64 " 0 0 0 0 0\n",
					virtualSize / B_PAGE_SIZE, resident / B_PAGE_SIZE);
			} else if (strcmp(name, "comm") == 0) {
				char comm[16];
				thread_info threadInfo;
				team_info info;
				if (tid > 0 && get_thread_info(tid, &threadInfo) == B_OK)
					strlcpy(comm, threadInfo.name, sizeof(comm));
				else if (get_team_info(node.pid, &info) == B_OK)
					comm_from_args(info.args, comm, sizeof(comm));
				else
					comm[0] = '\0';
				out.Printf("%s\n", comm);
			} else if (strcmp(name, "cmdline") == 0)
				generate_strings(out, node.pid, false);
			else if (strcmp(name, "environ") == 0)
				generate_strings(out, node.pid, true);
			else if (strcmp(name, "maps") == 0)
				generate_maps(out, node.pid);
			else if (strcmp(name, "mounts") == 0)
				generate_mounts(out, node.pid, false);
			else if (strcmp(name, "mountinfo") == 0)
				generate_mounts(out, node.pid, true);
			else if (strcmp(name, "cgroup") == 0)
				out.Printf("0::/\n");
			else if (strcmp(name, "oom_score_adj") == 0)
				out.Printf("%" B_PRId32 "\n", team_oom_score_adj(node.pid));
			break;
		}
		case KIND_PID_FDINFO:
			generate_fdinfo(out, node.pid, node.fd);
			break;
		default:
			break;
	}
}


// #pragma mark - directory listings


struct proc_entry {
	char	name[40];
	uint8	type;		// LX_DT_*
};

struct entry_list {
	proc_entry*	entries;
	int32		count;
	int32		capacity;

	entry_list() : entries(NULL), count(0), capacity(0) {}
	~entry_list() { free(entries); }

	void Add(const char* name, uint8 type)
	{
		if (count == capacity) {
			int32 newCapacity = max_c(capacity * 2, (int32)32);
			proc_entry* bigger = (proc_entry*)realloc(entries,
				sizeof(proc_entry) * newCapacity);
			if (bigger == NULL)
				return;
			entries = bigger;
			capacity = newCapacity;
		}
		strlcpy(entries[count].name, name, sizeof(entries[count].name));
		entries[count].type = type;
		count++;
	}
};


//! R4: renguin_pidns_list()'s callback for the /proc listing
static void
add_pid_entry(int32 host, int32 local, void* cookie)
{
	char number[16];
	snprintf(number, sizeof(number), "%" B_PRId32, local);
	((entry_list*)cookie)->Add(number, LX_DT_DIR);
}


static void
add_sysfs_entry(void* cookie, const char* name, uint8 type)
{
	((entry_list*)cookie)->Add(name, type);
}


static void
list_directory(const proc_node& node, entry_list& list)
{
	list.Add(".", LX_DT_DIR);
	list.Add("..", LX_DT_DIR);
	char number[16];

	switch (node.kind) {
		case KIND_SYSFS:
			renguin_sysfs_list(node.path, &add_sysfs_entry, &list);
			break;
		case KIND_ROOT:
		{
			for (int i = 0; kRootFiles[i] != NULL; i++)
				list.Add(kRootFiles[i], LX_DT_REG);
			list.Add("self", LX_DT_LNK);
			list.Add("thread-self", LX_DT_LNK);
			list.Add("mounts", LX_DT_LNK);
			list.Add("sys", LX_DT_DIR);
				// (/proc/sys; R8's /sys is a root of its own)
			// R4: inside a PID namespace, only its teams, by its numbers
			if (renguin_pidns_list(&add_pid_entry, &list))
				break;
			int32 cookie = 0;
			team_info info;
			while (get_next_team_info(&cookie, &info) == B_OK) {
				snprintf(number, sizeof(number), "%" B_PRId32, info.team);
				list.Add(number, LX_DT_DIR);
			}
			break;
		}
		case KIND_SYS:
		{
			// direct children of node.name in kSysTree
			size_t prefixLength = strlen(node.name);
			for (int i = 0; kSysTree[i] != NULL; i++) {
				const char* entry = kSysTree[i];
				if (prefixLength > 0) {
					if (strncmp(entry, node.name, prefixLength) != 0
						|| entry[prefixLength] != '/') {
						continue;
					}
					entry += prefixLength + 1;
				}
				size_t length = strlen(entry);
				if (length == 0)
					continue;
				const char* slash = strchr(entry, '/');
				if (slash != NULL && slash != entry + length - 1)
					continue;		// deeper
				char name[40];
				strlcpy(name, entry, min_c(sizeof(name),
					(size_t)(slash != NULL ? slash - entry + 1 : length + 1)));
				list.Add(name, slash != NULL ? LX_DT_DIR : LX_DT_REG);
			}
			break;
		}
		case KIND_PID_DIR:
			for (int i = 0; kPidFiles[i] != NULL; i++)
				list.Add(kPidFiles[i], LX_DT_REG);
			list.Add("exe", LX_DT_LNK);
			list.Add("cwd", LX_DT_LNK);
			list.Add("root", LX_DT_LNK);
			list.Add("fd", LX_DT_DIR);
			list.Add("fdinfo", LX_DT_DIR);
			list.Add("task", LX_DT_DIR);
			list.Add("ns", LX_DT_DIR);
			break;
		case KIND_PID_NS_DIR:
			list.Add("cgroup", LX_DT_LNK);
			list.Add("ipc", LX_DT_LNK);
			list.Add("mnt", LX_DT_LNK);
			list.Add("net", LX_DT_LNK);
			list.Add("pid", LX_DT_LNK);
			list.Add("pid_for_children", LX_DT_LNK);
			list.Add("user", LX_DT_LNK);
			list.Add("uts", LX_DT_LNK);
			break;
		case KIND_PID_FD_DIR:
		case KIND_PID_FDINFO_DIR:
		{
			uint32 cookie = 0;
			fd_info info;
			while (_kern_get_next_fd_info(node.pid, &cookie, &info,
					sizeof(info)) == B_OK) {
				snprintf(number, sizeof(number), "%d", info.number);
				list.Add(number, node.kind == KIND_PID_FD_DIR ? LX_DT_LNK
					: LX_DT_REG);
			}
			break;
		}
		case KIND_PID_TASK_DIR:
		{
			int32 cookie = 0;
			thread_info info;
			while (get_next_thread_info(node.pid, &cookie, &info) == B_OK) {
				int32 tid = renguin_pid_view(info.thread);
				if (tid <= 0)
					continue;
				snprintf(number, sizeof(number), "%" B_PRId32, tid);
				list.Add(number, LX_DT_DIR);
			}
			break;
		}
		case KIND_TASK_DIR:
			for (int i = 0; kTaskFiles[i] != NULL; i++)
				list.Add(kTaskFiles[i], LX_DT_REG);
			break;
		default:
			break;
	}
}


// #pragma mark - open files


/*!	What a program's open /proc file is: an open file description of
	Renguin's own (the descriptor's ops below), holding the snapshot taken
	at open() in kernel memory. It has no name and no node, so no other
	team can open, read or change it (before R2 review it was an unlinked
	temporary file, reachable by name until the unlink). dup(), fork(),
	exec and SCM_RIGHTS share the descriptor, as Linux's struct file.

	R2: a user namespace's map, setgroups and ns/user files carry a handle
	(userns.cpp) that lives and dies with the descriptor: writes reach it
	through this descriptor's write hook only, so a write to any other
	descriptor costs nothing extra, and a descriptor number reused by
	dup2() in another thread cannot take it over.

	The position is the content's own (descriptor->pos stays -1), so that
	the write hook tells write() (position -1) from pwrite() (an offset),
	as Linux's seq_file does by clearing FMODE_PWRITE.
*/
struct proc_content {
	mutex		lock;
	char*		data;
	size_t		size;
	size_t		capacity;
	off_t		position;		// read() and write(); under the lock
	bool		writable;		// oom_score_adj: writes change the content
	struct stat	st;				// what fstat() reports
	char		link[kMaxProcPath];		// readlink() of /proc/<pid>/fd/<n>
	char		reopen[kMaxProcPath];	// "": reopening it duplicates it
	struct renguin_userns_handle* handle;
	team_id		charged_team;	// whose budget \a charged is counted in
	size_t		charged;
	bool		path_only;		// R8: an O_PATH descriptor of a /sys link:
								// read() and write() give EBADF
	team_id		oom_team;		// R19: /proc/<pid>/oom_score_adj: the team
								// a write sets it for; -1 for other files
};

static const size_t kMaxWritableContent = 4096;


/*!	R2 review (second round): what open /proc files may hold. Each keeps its
	snapshot in kernel heap until its descriptor is freed, and descriptors
	outlive their opener (fork(), SCM_RIGHTS), so the bytes are counted:
	against the team that opened the file, kTeamContentBudget, and against
	all teams together, kContentBudget. An open() past either fails with
	ENOMEM, as Linux's does when seq_file cannot get memory; the bytes come
	back when the descriptor is freed, whoever holds it last. A budget, not
	a pageable area or generation per read: the snapshot stays what the
	open saw (section 4.2's documented behaviour) and the reads stay
	cheap, and the bound holds without depending on swap. A team charged
	to the limit can still fork() children, each with a budget of its own,
	so the global budget is the bound on what Linux teams can pin together;
	it is far above what programs keep open (a /proc/self/maps is a few
	KiB to a few hundred, read and closed).
*/
static const size_t kTeamContentBudget = 8 * 1024 * 1024;
static const size_t kContentBudget = 64 * 1024 * 1024;
static const size_t kContentOverhead = sizeof(proc_content) + 64;

struct content_charge {
	content_charge*	next;
	team_id			team;
	size_t			bytes;
};

static mutex sContentBudgetLock = MUTEX_INITIALIZER("renguin /proc budget");
static content_charge* sContentCharges = NULL;
static size_t sContentCharged = 0;


//! Counts \a bytes for \a team: false (ENOMEM) past either budget.
static bool
charge_content(team_id team, size_t bytes)
{
	content_charge* fresh = (content_charge*)malloc(sizeof(content_charge));
	MutexLocker locker(sContentBudgetLock);
	content_charge* charge = sContentCharges;
	while (charge != NULL && charge->team != team)
		charge = charge->next;
	size_t teamBytes = charge != NULL ? charge->bytes : 0;
	if (bytes > kContentBudget - sContentCharged
		|| bytes > kTeamContentBudget - teamBytes
		|| (charge == NULL && fresh == NULL)) {
		locker.Unlock();
		free(fresh);
		return false;
	}
	if (charge == NULL) {
		charge = fresh;
		fresh = NULL;
		charge->team = team;
		charge->bytes = 0;
		charge->next = sContentCharges;
		sContentCharges = charge;
	}
	charge->bytes += bytes;
	sContentCharged += bytes;
	locker.Unlock();
	free(fresh);
	return true;
}


static void
uncharge_content(team_id team, size_t bytes)
{
	content_charge* gone = NULL;
	{
		MutexLocker locker(sContentBudgetLock);
		sContentCharged -= bytes;
		for (content_charge** link = &sContentCharges; *link != NULL;
				link = &(*link)->next) {
			content_charge* charge = *link;
			if (charge->team != team)
				continue;
			charge->bytes -= bytes;
			if (charge->bytes == 0) {
				*link = charge->next;
				gone = charge;
			}
			break;
		}
	}
	free(gone);
}


static status_t
content_close(struct file_descriptor* descriptor)
{
	return B_OK;
}


static void
content_free(struct file_descriptor* descriptor)
{
	proc_content* content = (proc_content*)descriptor->cookie;
	if (content == NULL)
		return;
	if (content->handle != NULL)
		renguin_userns_handle_free(content->handle);
	mutex_destroy(&content->lock);
	free(content->data);
	uncharge_content(content->charged_team, content->charged);
	free(content);
}


static status_t
content_read(struct file_descriptor* descriptor, off_t pos, void* buffer,
	size_t* _length)
{
	proc_content* content = (proc_content*)descriptor->cookie;
	MutexLocker locker(content->lock);
	if (content->path_only)
		return B_FILE_ERROR;	// EBADF, as Linux's O_PATH descriptors
	off_t position = pos == -1 ? content->position : pos;
	size_t length = 0;
	if (position >= 0 && (uint64)position < content->size) {
		length = min_c(*_length, content->size - (size_t)position);
		if (user_memcpy(buffer, content->data + position, length) != B_OK)
			return B_BAD_ADDRESS;
	}
	if (pos == -1)
		content->position += length;
	*_length = length;
	return B_OK;
}


//! Linux's errno for the write hook: the Haiku code renguin_encode() maps
//! back to it.
static status_t
status_from_linux(int64 error)
{
	switch (-error) {
		case LX_EPERM:
			return EPERM;
		case LX_ESPIPE:
			return ESPIPE;
		case LX_ENOMEM:
			return ENOMEM;
		case LX_EFAULT:
			return EFAULT;
		case LX_EBADF:
			return EBADF;
		default:
			return EINVAL;
	}
}


static status_t
content_write(struct file_descriptor* descriptor, off_t pos,
	const void* buffer, size_t* _length)
{
	proc_content* content = (proc_content*)descriptor->cookie;
	MutexLocker locker(content->lock);
	if (content->path_only)
		return B_FILE_ERROR;
	if (content->handle != NULL) {
		// a map or setgroups file: map_write(), proc_setgroups_write()
		if (pos != -1)
			return ESPIPE;
		int64 result = renguin_userns_handle_write(content->handle,
			(uint64)(addr_t)buffer, *_length, content->position);
		if (result < 0)
			return status_from_linux(result);
		content->position += result;
		*_length = (size_t)result;
		return B_OK;
	}
	if (!content->writable)
		return EBADF;
	if (content->oom_team >= 0) {
		// R19: each write() sets the value, as on Linux; the descriptor's
		// content stays what it was at open()
		char text[24];
		size_t length = *_length;
		if (length >= sizeof(text))
			return EINVAL;
		if (user_memcpy(text, buffer, length) != B_OK)
			return B_BAD_ADDRESS;
		return set_team_oom_score_adj(content->oom_team, text, length);
	}

	off_t position = pos == -1 ? content->position : pos;
	size_t length = *_length;
	if (position < 0 || (uint64)position + length > kMaxWritableContent)
		return EINVAL;
	size_t end = (size_t)position + length;
	if (end > content->capacity) {
		char* data = (char*)realloc(content->data, end);
		if (data == NULL)
			return ENOMEM;
		content->data = data;
		content->capacity = end;
	}
	if (end > content->size) {
		if ((size_t)position > content->size)
			memset(content->data + content->size, 0, position - content->size);
	}
	if (user_memcpy(content->data + position, buffer, length) != B_OK)
		return B_BAD_ADDRESS;
	if (end > content->size)
		content->size = end;
	if (pos == -1)
		content->position = end;
	return B_OK;
}


static off_t
content_seek(struct file_descriptor* descriptor, off_t pos, int seekType)
{
	proc_content* content = (proc_content*)descriptor->cookie;
	MutexLocker locker(content->lock);
	off_t position;
	switch (seekType) {
		case SEEK_SET:
			position = pos;
			break;
		case SEEK_CUR:
			position = content->position + pos;
			break;
		case SEEK_END:
			position = (off_t)content->size + pos;
			break;
		default:
			return B_BAD_VALUE;
	}
	if (position < 0)
		return B_BAD_VALUE;
	content->position = position;
	return position;
}


static status_t
content_set_flags(struct file_descriptor* descriptor, int flags)
{
	return B_OK;
}


static status_t
content_read_stat(struct file_descriptor* descriptor, struct stat* st)
{
	proc_content* content = (proc_content*)descriptor->cookie;
	*st = content->st;
	return B_OK;
}


static struct fd_ops sContentOps = {
	&content_close,
	&content_free,
	&content_read,
	&content_write,
	NULL,	// readv: the loop over content_read()
	NULL,	// writev: the loop over content_write()
	&content_seek,
	NULL,	// ioctl
	&content_set_flags,
	NULL,	// select: always ready, as for a file
	NULL,	// deselect
	NULL,	// read_dir
	NULL,	// rewind_dir
	&content_read_stat,
	NULL,	// write_stat
};


/*!	A new descriptor in the calling team for \a size bytes of \a data. The
	descriptor is complete, \a handle included, before it is installed in
	the team's table, so no other thread sees it half made. \a access is
	the Linux access mode; \a st what fstat() reports; \a link what
	readlink() of /proc/<pid>/fd/<n> says; \a reopen the /proc path that
	opening that link opens again (NULL: none). On success the descriptor
	owns \a handle; on failure the caller still does.
*/
static int64
open_content(const char* data, size_t size, uint64 access, bool writable,
	bool closeOnExec, const struct stat* st, const char* link,
	const char* reopen, struct renguin_userns_handle* handle,
	bool pathOnly = false, team_id oomTeam = -1)
{
	// the budget first: what the descriptor will hold, a writable file's
	// room to grow included
	team_id team = thread_get_current_thread()->team->id;
	size_t charged = kContentOverhead + size
		+ (writable ? kMaxWritableContent : 0);
	if (!charge_content(team, charged))
		return -LX_ENOMEM;
	proc_content* content = (proc_content*)calloc(1, sizeof(proc_content));
	if (content == NULL) {
		uncharge_content(team, charged);
		return -LX_ENOMEM;
	}
	content->charged_team = team;
	content->charged = charged;
	content->data = (char*)malloc(size > 0 ? size : 1);
	if (content->data == NULL) {
		free(content);
		uncharge_content(team, charged);
		return -LX_ENOMEM;
	}
	memcpy(content->data, data, size);
	content->size = content->capacity = size;
	content->writable = writable;
	content->path_only = pathOnly;
	content->oom_team = oomTeam;
	content->st = *st;
	strlcpy(content->link, link, sizeof(content->link));
	if (reopen != NULL)
		strlcpy(content->reopen, reopen, sizeof(content->reopen));
	mutex_init(&content->lock, "renguin /proc file");

	file_descriptor* descriptor = alloc_fd();
	if (descriptor == NULL) {
		mutex_destroy(&content->lock);
		free(content->data);
		free(content);
		uncharge_content(team, charged);
		return -LX_ENOMEM;
	}
	content->handle = handle;
	descriptor->ops = &sContentOps;
	descriptor->cookie = content;
	descriptor->open_mode = access == LX_O_WRONLY ? O_WRONLY
		: access == LX_O_RDWR ? O_RDWR : O_RDONLY;

	io_context* context = get_current_io_context(false);
	rw_lock_write_lock(&context->lock);
	int fd = new_fd(context, descriptor);
	if (fd < 0) {
		rw_lock_write_unlock(&context->lock);
		// the handle stays the caller's: detach the cookie, then free
		// it here (not content_free())
		descriptor->ops = NULL;
		descriptor->cookie = NULL;
		put_fd(descriptor);
		mutex_destroy(&content->lock);
		free(content->data);
		free(content);
		uncharge_content(team, charged);
		return renguin_encode(fd);
	}
	fd_set_close_on_exec(context, fd, closeOnExec);
	fd_set_close_on_fork(context, fd, false);
	rw_lock_write_unlock(&context->lock);
	return fd;
}


/*!	The open /proc file \a fd of the calling team, with a reference the
	caller puts (put_fd()), or NULL.
*/
static file_descriptor*
get_content(int fd)
{
	file_descriptor* descriptor = get_fd(get_current_io_context(false), fd);
	if (descriptor == NULL)
		return NULL;
	if (descriptor->ops != &sContentOps) {
		put_fd(descriptor);
		return NULL;
	}
	return descriptor;
}


/*!	R3a: an open /proc directory. A descriptor of Renguin's own, like an
	open /proc file (open_content()): the directory's path and the read
	position (an entry index, shared by dup()s, as Linux's f_pos) are in
	it. getdents64 (renguin_proc_getdents()) and the read_dir hook list the
	directory as it is at each read; the *at() calls take the path as their
	base (proc_dir_for_fd()).
*/
static void fill_stat(const proc_node& node, struct stat* st);


struct proc_dir {
	mutex		lock;
	uint32		position;
	char		path[kMaxProcPath];
};


static status_t
dir_close(struct file_descriptor* descriptor)
{
	return B_OK;
}


static void
dir_free(struct file_descriptor* descriptor)
{
	proc_dir* dir = (proc_dir*)descriptor->cookie;
	if (dir == NULL)
		return;
	mutex_destroy(&dir->lock);
	free(dir);
}


static status_t
dir_read(struct file_descriptor* descriptor, off_t pos, void* buffer,
	size_t* _length)
{
	return B_IS_A_DIRECTORY;
}


static off_t
dir_seek(struct file_descriptor* descriptor, off_t pos, int seekType)
{
	proc_dir* dir = (proc_dir*)descriptor->cookie;
	MutexLocker locker(dir->lock);
	int64 position;
	if (seekType == SEEK_SET)
		position = pos;
	else if (seekType == SEEK_CUR)
		position = dir->position + pos;
	else
		return B_BAD_VALUE;
	if (position < 0 || position > INT32_MAX)
		return B_BAD_VALUE;
	dir->position = (uint32)position;
	return position;
}


static status_t
dir_set_flags(struct file_descriptor* descriptor, int flags)
{
	return B_OK;
}


static void
dir_stat(const char* procPath, struct stat* st)
{
	proc_node node;
	if (!lookup(procPath, true, &node)) {
		// The process is gone; still a directory.
		memset(&node, 0, sizeof(node));
		node.type = PROC_DIR;
		strlcpy(node.path, procPath, sizeof(node.path));
	}
	fill_stat(node, st);
}


static status_t
dir_read_stat(struct file_descriptor* descriptor, struct stat* st)
{
	proc_dir* dir = (proc_dir*)descriptor->cookie;
	dir_stat(dir->path, st);
	return B_OK;
}


static uint64 entry_inode(const char* dirPath, const char* name);


/*!	The stable inode number of the /proc or /sys node at \a path: its
	64-bit FNV-1a hash, 63 bits of it. An i386 program sees it folded to
	32 bits (i386_inode(), ia32.cpp; review of #133): its 32-bit
	stat() and readdir() fail with EOVERFLOW on a larger one, and folding
	it for every program would make collisions likely on a busy system
	(fts, find -samefile, du and tar compare inode numbers).
*/
static uint64
path_inode(const char* path)
{
	uint64 hash = 1469598103934665603ULL;
	for (const char* p = path; *p != '\0'; p++)
		hash = (hash ^ (uint8)*p) * 1099511628211ULL;
	return hash & 0x7fffffffffffffffULL;
}


/*!	Haiku's read_dir: one entry at a time, as Haiku's dirent (readdir() of
	a native program handed such a descriptor; Linux programs go through
	getdents64).
*/
static status_t
dir_read_dir(struct io_context* ioContext, struct file_descriptor* descriptor,
	struct dirent* buffer, size_t bufferSize, uint32* _count)
{
	proc_dir* dir = (proc_dir*)descriptor->cookie;
	proc_node node;
	entry_list list;
	if (lookup(dir->path, true, &node) && node.type == PROC_DIR)
		list_directory(node, list);
	MutexLocker locker(dir->lock);
	if ((int32)dir->position >= list.count || *_count == 0) {
		*_count = 0;
		return B_OK;
	}
	const proc_entry& entry = list.entries[dir->position];
	size_t nameLength = strlen(entry.name);
	size_t length = offsetof(struct dirent, d_name) + nameLength + 1;
	if (length > bufferSize)
		return B_BUFFER_OVERFLOW;
	struct dirent kernelEntry;
	memset(&kernelEntry, 0, sizeof(kernelEntry));
	kernelEntry.d_dev = PROC_DEVICE;
	kernelEntry.d_pdev = PROC_DEVICE;
	kernelEntry.d_ino = entry_inode(dir->path, entry.name);
	kernelEntry.d_pino = 1;
	kernelEntry.d_reclen = (unsigned short)length;
	if (user_memcpy(buffer, &kernelEntry, offsetof(struct dirent, d_name))
			!= B_OK
		|| user_memcpy(buffer->d_name, entry.name, nameLength + 1) != B_OK) {
		return B_BAD_ADDRESS;
	}
	dir->position++;
	*_count = 1;
	return B_OK;
}


static status_t
dir_rewind_dir(struct file_descriptor* descriptor)
{
	proc_dir* dir = (proc_dir*)descriptor->cookie;
	MutexLocker locker(dir->lock);
	dir->position = 0;
	return B_OK;
}


static struct fd_ops sDirOps = {
	&dir_close,
	&dir_free,
	&dir_read,
	NULL,	// write
	NULL,	// readv
	NULL,	// writev
	&dir_seek,
	NULL,	// ioctl
	&dir_set_flags,
	NULL,	// select
	NULL,	// deselect
	&dir_read_dir,
	&dir_rewind_dir,
	&dir_read_stat,
	NULL,	// write_stat
};


/*!	The open /proc directory \a fd of the calling team, with a reference
	the caller puts (put_fd()), or NULL.
*/
static file_descriptor*
get_dir(int fd)
{
	if (fd < 0)
		return NULL;
	file_descriptor* descriptor = get_fd(get_current_io_context(false), fd);
	if (descriptor == NULL)
		return NULL;
	if (descriptor->ops != &sDirOps) {
		put_fd(descriptor);
		return NULL;
	}
	return descriptor;
}


//!	The /proc directory an FD stands for, if any.
static bool
proc_dir_for_fd(int fd, char* path, size_t pathSize)
{
	file_descriptor* descriptor = get_dir(fd);
	if (descriptor == NULL)
		return false;
	proc_dir* dir = (proc_dir*)descriptor->cookie;
	strlcpy(path, dir->path, pathSize);
	put_fd(descriptor);
	return true;
}


//!	A new descriptor of the /proc directory \a procPath.
static int64
open_dir(const char* procPath, bool closeOnExec)
{
	proc_dir* dir = (proc_dir*)calloc(1, sizeof(proc_dir));
	if (dir == NULL)
		return -LX_ENOMEM;
	mutex_init(&dir->lock, "renguin /proc directory");
	strlcpy(dir->path, procPath, sizeof(dir->path));

	file_descriptor* descriptor = alloc_fd();
	if (descriptor == NULL) {
		mutex_destroy(&dir->lock);
		free(dir);
		return -LX_ENOMEM;
	}
	descriptor->ops = &sDirOps;
	descriptor->cookie = dir;
	descriptor->open_mode = O_RDONLY;

	io_context* context = get_current_io_context(false);
	rw_lock_write_lock(&context->lock);
	int fd = new_fd(context, descriptor);
	if (fd < 0) {
		rw_lock_write_unlock(&context->lock);
		put_fd(descriptor);
		return renguin_encode(fd);
	}
	fd_set_close_on_exec(context, fd, closeOnExec);
	fd_set_close_on_fork(context, fd, false);
	rw_lock_write_unlock(&context->lock);
	return fd;
}


// #pragma mark - entry points


void
renguin_procfs_init()
{
	random_uuid(sBootID);
}


void
renguin_proc_init_team(renguin_team* data)
{
	(void)data;
}


static void
fill_stat(const proc_node& node, struct stat* st)
{
	memset(st, 0, sizeof(*st));
	st->st_dev = PROC_DEVICE;
	// a stable inode number per path
	st->st_ino = (ino_t)path_inode(node.path);
	if (node.kind == KIND_SYSFS) {
		// R8: sysfs as Linux shows it: directories 0755, attributes 0444
		// with the size of a page, owned by root
		st->st_dev = SYS_DEVICE;
		st->st_mode = node.type == PROC_DIR ? S_IFDIR | 0755
			: node.type == PROC_LINK ? S_IFLNK | 0777 : S_IFREG | 0444;
		st->st_nlink = node.type == PROC_DIR ? 2 : 1;
		st->st_size = node.type == PROC_FILE ? RENGUIN_SYSFS_ATTR_MAX : 0;
		st->st_blksize = 4096;
		bigtime_t now = real_time_clock_usecs();
		st->st_atim.tv_sec = st->st_mtim.tv_sec = st->st_ctim.tv_sec
			= st->st_crtim.tv_sec = now / 1000000;
		return;
	}
	switch (node.type) {
		case PROC_DIR:
		{
			st->st_mode = S_IFDIR | 0555;
			st->st_nlink = 2;
			// batch 16: a task directory links each thread's directory,
			// as on Linux; Chromium's child processes check this count
			// (sandbox::ThreadHelpers::IsSingleThreaded() CHECKs that it
			// is at least 3, and the GPU process crashed on 2)
			team_info teamInfo;
			if (node.kind == KIND_PID_TASK_DIR && node.pid > 0
				&& get_team_info(node.pid, &teamInfo) == B_OK
				&& teamInfo.thread_count > 0) {
				st->st_nlink = 2 + teamInfo.thread_count;
			}
			break;
		}
		case PROC_LINK:
			st->st_mode = S_IFLNK | 0777;
			st->st_nlink = 1;
			break;
		default:
			st->st_mode = S_IFREG
				| ((node.kind == KIND_PID_FILE
					&& (strcmp(node.name, "oom_score_adj") == 0
						|| is_userns_file(node.name)))
					|| (node.kind == KIND_SYS
						&& strcmp(node.name, "user/max_user_namespaces")
							== 0) ? 0644 : 0444);
			st->st_nlink = 1;
			break;
	}
	team_info info;
	if (node.pid > 0 && get_team_info(node.pid, &info) == B_OK) {
		// host IDs: stat_to_linux() shows them as the reader sees them
		st->st_uid = info.uid;
		st->st_gid = info.gid;
	}
	st->st_blksize = 1024;
	bigtime_t now = real_time_clock_usecs();
	st->st_atim.tv_sec = st->st_mtim.tv_sec = st->st_ctim.tv_sec
		= st->st_crtim.tv_sec = now / 1000000;
}


/*!	For the links that lead out of /proc into the file system (exe, cwd,
	root): the host path of the target, in a heap buffer the caller frees.
*/
static int64
link_host_path(const proc_node& node, char** _host)
{
	char* buffers = (char*)malloc(B_PATH_NAME_LENGTH * 2);
	if (buffers == NULL)
		return -LX_ENOMEM;
	char* host = buffers;
	char* target = buffers + B_PATH_NAME_LENGTH;
	int64 result = link_target(node, target, B_PATH_NAME_LENGTH);
	if (result != 0) {
		free(buffers);
		return result;
	}
	if (renguin_resolve_in_root(target, RENGUIN_PATH_FOLLOW_LEAF, host,
			B_PATH_NAME_LENGTH) != B_OK) {
		strlcpy(host, target, B_PATH_NAME_LENGTH);
	}
	*_host = host;
	return 0;
}


static bool
leads_out(const proc_node& node)
{
	return node.kind == KIND_PID_EXE || node.kind == KIND_PID_CWD
		|| node.kind == KIND_PID_ROOT;
}


/*!	R3a (security model section 4.3, "/proc magic links"): the object
	/proc/<pid>/exe, cwd or root leads to, by vnode, for a team in a mount
	namespace: never by a host path walked again. B_BAD_TYPE when
	\a procPath names something else (or nothing: procfs answers then).
	**Deviation:** only the calling team's own (EACCES for another's; R7's
	ptrace check opens them). The executable is the vnode the team keeps
	a reference to (security review: never looked up by its node again),
	with the flags of the mount it was executed from.
*/
status_t
renguin_proc_link_vnode(const char* procPath, struct vnode** _vnode,
	uint32* _mountFlags, bool* _exact, int32* _recordedMount,
	char* recordedPath, size_t recordedPathSize)
{
	*_mountFlags = 0;
	*_exact = false;
	if (_recordedMount != NULL)
		*_recordedMount = -1;
	if (recordedPath != NULL && recordedPathSize > 0)
		recordedPath[0] = '\0';
	proc_node node;
	if (!lookup(procPath, false, &node))
		return B_BAD_TYPE;
	if (node.type != PROC_LINK
		|| (!leads_out(node) && node.kind != KIND_PID_FD)) {
		return B_BAD_TYPE;
	}
	if (node.pid != thread_get_current_thread()->team->id)
		return B_PERMISSION_DENIED;
	if (node.kind == KIND_PID_FD) {
		// R5: /proc/self/fd/<n> of a file or directory leads to it, by
		// vnode (bubblewrap 0.12 mounts through these links); a generated
		// directory is renguin_proc_fd_generated()'s, anything else
		// (sockets, pipes) procfs's
		char generated[kMaxProcPath];
		if (proc_dir_for_fd(node.fd, generated, sizeof(generated)))
			return B_BAD_TYPE;
		// PR #108 review, third round: the vnode, the flags and the record
		// all of one open file description (a sibling thread can dup2()
		// another onto the number between two lookups of it)
		int pinned = renguin_pin_fd(node.fd);
		if (pinned < 0)
			return B_BAD_TYPE;
		file_descriptor* descriptor = get_fd(get_current_io_context(true),
			pinned);
		bool ours = descriptor != NULL && (descriptor->ops == &sDirOps
			|| descriptor->ops == &sContentOps);
		if (descriptor != NULL)
			put_fd(descriptor);
		struct vnode* vnode;
		if (descriptor == NULL || ours
			|| vfs_get_vnode_from_path_fd(pinned, true, &vnode) != B_OK) {
			_kern_close(pinned);
			return B_BAD_TYPE;
		}
		*_vnode = vnode;
		// the flags of the mount it was opened through, when the
		// namespace's walk opened it (renguin_install_kernel_fd_marked())
		uint32 mountFlags = renguin_fd_mount_flags(pinned, true);
		if ((mountFlags & RENGUIN_MNT_KNOWN) != 0) {
			*_mountFlags = mountFlags & ~(uint32)RENGUIN_MNT_KNOWN;
			*_exact = true;
		}
		if (_recordedMount != NULL)
			*_recordedMount = renguin_ns_fd_mount(pinned, true);
		if (recordedPath != NULL && recordedPathSize > 0
			&& !renguin_ns_fd_path(pinned, recordedPath, recordedPathSize,
				true)) {
			recordedPath[0] = '\0';
		}
		_kern_close(pinned);
		return B_OK;
	}
	renguin_team* data = renguin_current_team();
	switch (node.kind) {
		case KIND_PID_EXE:
			if (data == NULL || data->exe_vnode == NULL)
				return B_ENTRY_NOT_FOUND;
			vfs_acquire_vnode(data->exe_vnode);
			*_vnode = data->exe_vnode;
			*_mountFlags = data->exe_mount_flags;
			*_exact = true;
			return B_OK;
		case KIND_PID_CWD:
			return renguin_ns_cwd_vnode(_vnode, _mountFlags);
		default:
			return renguin_ns_root_vnode(_vnode);
	}
}


//! R5: the descriptor \a procPath (/proc/<pid>/fd/<n>) names, if the
//! calling team's own; -1 otherwise
int
renguin_proc_fd_of(const char* procPath)
{
	proc_node node;
	if (!lookup(procPath, false, &node) || node.type != PROC_LINK
		|| node.kind != KIND_PID_FD
		|| node.pid != thread_get_current_thread()->team->id) {
		return -1;
	}
	return node.fd;
}


/*!	R5: whether \a procPath is the calling team's own /proc/<pid>/fd/<n> of a
	generated directory (one of /proc or /sys); its path in \a generated
*/
bool
renguin_proc_fd_generated(const char* procPath, char* generated, size_t size)
{
	proc_node node;
	if (!lookup(procPath, false, &node) || node.type != PROC_LINK
		|| node.kind != KIND_PID_FD
		|| node.pid != thread_get_current_thread()->team->id) {
		return false;
	}
	return proc_dir_for_fd(node.fd, generated, size);
}


/*!	Security review of R3a: what a namespace's team does with exe, cwd or
	root, by the object's vnode (renguin_ns_proc_object(): its own team's
	only, EACCES for another's). Never a host path. Returns a negative
	Linux errno, or 0 with the object (and its mount's flags).
*/
static int64
ns_link_object(const char* procPath, struct vnode** _vnode, uint32* _flags)
{
	status_t status = renguin_ns_proc_object(procPath, _vnode, _flags);
	if (status == B_BAD_TYPE)
		return -LX_ENOENT;
	return status == B_OK ? 0 : renguin_encode(status);
}


//! stat() of what /proc/<pid>/fd/<n> refers to.
static status_t
stat_fd_target(const proc_node& node, struct stat* st)
{
	if (node.pid == thread_get_current_thread()->team->id)
		return vfs_read_stat(node.fd, NULL, false, st, false);
	uint32 cookie = 0;
	fd_info info;
	while (_kern_get_next_fd_info(node.pid, &cookie, &info, sizeof(info))
			== B_OK) {
		if (info.number == node.fd)
			return vfs_stat_node_ref(info.device, info.node, st);
	}
	return B_ENTRY_NOT_FOUND;
}


int64
renguin_proc_stat(const char* procPath, bool followLeaf, struct stat* st)
{
	proc_node node;
	if (!lookup(procPath, followLeaf, &node))
		return -LX_ENOENT;

	if (node.type == PROC_LINK && followLeaf) {
		// exe, cwd, root and fd/<n> lead out of /proc.
		if (node.kind == KIND_PID_FD) {
			status_t status = stat_fd_target(node, st);
			return status == B_OK ? 0 : renguin_encode(status);
		}
		if (leads_out(node) && renguin_ns_active()) {
			struct vnode* object;
			uint32 flags;
			int64 result = ns_link_object(procPath, &object, &flags);
			if (result != 0)
				return result;
			status_t status = vfs_stat_vnode(object, st);
			vfs_put_vnode(object);
			return status == B_OK ? 0 : renguin_encode(status);
		}
		if (leads_out(node)) {
			char* host;
			int64 result = link_host_path(node, &host);
			if (result != 0)
				return result;
			status_t status = vfs_read_stat(-1, host, true, st, true);
			free(host);
			return status == B_OK ? 0 : renguin_encode(status);
		}
		if (node.kind == KIND_PID_NS) {
			// R2: the namespace's nsfs inode (the number in the link)
			if (!renguin_may_read_team(node.pid))
				return -LX_EACCES;
			if (!renguin_userns_proc_stat(node.pid, node.name, st))
				return -LX_ENOENT;
			return 0;
		}
	}
	fill_stat(node, st);
	return 0;
}


int64
renguin_proc_readlink(const char* procPath, char* target, size_t size)
{
	proc_node node;
	if (!lookup(procPath, false, &node))
		return -LX_ENOENT;
	if (node.type != PROC_LINK)
		return -LX_EINVAL;
	int64 result = link_target(node, target, size);
	if (result != 0)
		return result;
	return strlen(target);
}


int64
renguin_proc_open(const char* procPath, uint64 flags)
{
	bool closeOnExec = (flags & LX_O_CLOEXEC) != 0;
	bool follow = (flags & LX_O_NOFOLLOW) == 0;
	uint64 access = flags & LX_O_ACCMODE;

	proc_node node;
	if (!lookup(procPath, follow, &node)) {
		return (flags & LX_O_CREAT) != 0 ? -LX_EACCES : -LX_ENOENT;
	}

	if (node.type == PROC_LINK) {
		if (!follow && node.kind == KIND_SYSFS
			&& (flags & LX_O_PATH) == LX_O_PATH) {
			// R8: O_PATH | O_NOFOLLOW gives the link itself, as on Linux
			// (systemd's chase() walks /sys so: fstat() says S_IFLNK, then
			// readlinkat() of the name); it can only be fstat()ed and
			// closed
			struct stat st;
			fill_stat(node, &st);
			char target[kMaxProcPath];
			if (!renguin_sysfs_readlink(node.path, target, sizeof(target)))
				return -LX_ENOENT;
			return open_content("", 0, LX_O_RDONLY, false, closeOnExec, &st,
				node.path, NULL, NULL, true);
		}
		if (!follow)
			return -LX_ELOOP;
		if (node.kind == KIND_PID_FD
			&& node.pid == thread_get_current_thread()->team->id) {
			// Linux reopens the file: a new open file description with
			// the access mode asked for (vfs_reopen_fd(), Renga). /proc
			// directory FDs and descriptors that cannot be reopened
			// (sockets, pipes' other objects) fall back to a duplicate,
			// which shares the position and the access mode.
			// An open /proc file is opened again by its path (Linux's
			// proc_reg_open() for the same inode), with the caller's
			// credentials; one with none (ns/user) is duplicated.
			char reopen[kMaxProcPath];
			if (content_names(node.fd, NULL, 0, reopen, sizeof(reopen))
				&& reopen[0] != '\0') {
				return renguin_proc_open(reopen, flags);
			}
			int fd = ENXIO;
			// PR #108 review, third round: the flags, the check and the
			// reopen all of one open file description (a sibling thread
			// can dup2() another onto the number between two lookups)
			int pinned = renguin_pin_fd(node.fd);
			if (pinned < 0)
				return renguin_encode(pinned);
			// R3a: the reopened file is still under the mount it was
			// opened through: a read-only one refuses writing (Linux walks
			// the magic link to the same mount), and the new descriptor
			// keeps its flags
			uint32 mountFlags = renguin_fd_mount_flags(pinned, true);
			if ((mountFlags & RENGUIN_MNT_RDONLY) != 0
				&& (access != LX_O_RDONLY || (flags & LX_O_TRUNC) != 0)) {
				struct stat st;
				if (vfs_read_stat(pinned, NULL, false, &st, true) == B_OK
					&& (S_ISREG(st.st_mode) || S_ISDIR(st.st_mode)
						|| S_ISLNK(st.st_mode))) {
					_kern_close(pinned);
					return -LX_EROFS;
				}
			}
			file_descriptor* descriptor = get_fd(
				get_current_io_context(true), pinned);
			bool procDir = descriptor != NULL && descriptor->ops == &sDirOps;
			if (descriptor != NULL)
				put_fd(descriptor);
			if (!procDir) {
				int mode = (int)access
					| (closeOnExec ? O_CLOEXEC : 0)
					| ((flags & LX_O_TRUNC) != 0 ? O_TRUNC : 0)
					| ((flags & LX_O_APPEND) != 0 ? O_APPEND : 0)
					| ((flags & LX_O_NONBLOCK) != 0 ? O_NONBLOCK : 0);
				// PR #108 review, second round: the new descriptor is a
				// kernel one, marked before it is published in the team's
				// table (a sibling thread could otherwise give its number to
				// another open in between)
				int kernelFD = vfs_reopen_fd(pinned, mode, true);
				fd = kernelFD >= 0 ? renguin_install_kernel_fd_marked(
						kernelFD, closeOnExec, mountFlags, false, NULL, -1)
					: kernelFD;
			}
			if (fd == ENXIO) {
				// a duplicate of the same description (no new rights)
				fd = renguin_install_kernel_fd(pinned, closeOnExec);
				pinned = -1;		// closed by renguin_install_kernel_fd()
			}
			if (pinned >= 0)
				_kern_close(pinned);
			return fd >= 0 ? fd : renguin_encode(fd);
		}
		if (leads_out(node) && renguin_ns_active()) {
			if (access != LX_O_RDONLY)
				return node.kind == KIND_PID_EXE ? -LX_EACCES : -LX_EISDIR;
			struct vnode* object;
			uint32 mountFlags;
			int64 result = ns_link_object(procPath, &object, &mountFlags);
			if (result != 0)
				return result;
			// PR #108 review, second round: marked before it is published
			int kernelFD = vfs_open_vnode_any(object,
				O_RDONLY | (closeOnExec ? O_CLOEXEC : 0), true);
			vfs_put_vnode(object);
			int fd = kernelFD >= 0 ? renguin_install_kernel_fd_marked(kernelFD,
					closeOnExec, mountFlags, false, NULL, -1)
				: kernelFD;
			return fd >= 0 ? fd : renguin_encode(fd);
		}
		if (leads_out(node)) {
			if (access != LX_O_RDONLY)
				return node.kind == KIND_PID_EXE ? -LX_EACCES : -LX_EISDIR;
			char* host;
			int64 result = link_host_path(node, &host);
			if (result != 0)
				return result;
			renguin_scratch scratch;
			renguin_scratch_init(&scratch);
			uint64 userPath = renguin_scratch_put(&scratch, host,
				strlen(host) + 1);
			free(host);
			if (userPath == 0)
				return -LX_EFAULT;
			int fd = node.kind == KIND_PID_EXE
				? _user_open(-1, (const char*)(addr_t)userPath,
					O_RDONLY | (closeOnExec ? O_CLOEXEC : 0), 0)
				: _user_open_dir(-1, (const char*)(addr_t)userPath);
			if (fd >= 0 && closeOnExec && node.kind != KIND_PID_EXE)
				_user_fcntl(fd, F_SETFD, FD_CLOEXEC);
			return fd >= 0 ? fd : renguin_encode(fd);
		}
		if (node.kind == KIND_PID_NS) {
			const char* name = "ns";
			if (strcmp(node.name, "mnt") == 0)
				name = "ns/mnt";
			else if (strcmp(node.name, "pid") == 0)
				name = "ns/pid";
			else if (strcmp(node.name, "pid_for_children") == 0)
				name = "ns/pid_for_children";
			char simpleName[16];
			if (renguin_simplens_kind(node.name) >= 0) {
				snprintf(simpleName, sizeof(simpleName), "ns/%s", node.name);
				name = simpleName;
			}
			return renguin_userns_proc_open(node.pid, name, flags, NULL,
				NULL);
		}
		return -LX_ENOENT;
	}

	if (node.type == PROC_DIR) {
		if (access != LX_O_RDONLY)
			return -LX_EISDIR;
		return open_dir(node.path, closeOnExec);
	}

	if ((flags & LX_O_DIRECTORY) != 0)
		return -LX_ENOTDIR;
	struct stat st;
	fill_stat(node, &st);
	if (node.kind == KIND_PID_FILE && is_userns_file(node.name)) {
		return renguin_userns_proc_open(node.pid, node.name, flags, &st,
			node.path);
	}
	if (node.kind == KIND_SYS
		&& strcmp(node.name, "user/max_user_namespaces") == 0) {
		// R5: writable (bubblewrap's --disable-userns)
		return renguin_userns_max_open(flags, &st, node.path);
	}
	// R6: another team's fdinfo, behind the ptrace read check (Linux's
	// proc_fdinfo_access_allowed())
	if (node.kind == KIND_PID_FDINFO
		&& node.pid != thread_get_current_thread()->team->id
		&& !renguin_may_read_team(node.pid)) {
		return -LX_EACCES;
	}
	// R7: the team's memory, as a debugger reads and writes it
	if ((node.kind == KIND_PID_FILE || node.kind == KIND_TASK_FILE)
		&& strcmp(node.name, "mem") == 0) {
		return renguin_ptrace_mem_open(node.pid, flags);
	}
	bool writable = node.kind == KIND_PID_FILE
		&& strcmp(node.name, "oom_score_adj") == 0;
	if (access != LX_O_RDONLY && !writable)
		return -LX_EACCES;

	proc_buffer content;
	generate(node, content);
	if (content.failed)
		return -LX_ENOMEM;
	return open_content(content.data != NULL ? content.data : "",
		content.size, access, writable, closeOnExec, &st, node.path,
		node.path, NULL, false, writable ? node.pid : -1);
}


int64
renguin_proc_access(const char* procPath, int mode, bool followLeaf)
{
	proc_node node;
	if (!lookup(procPath, followLeaf, &node))
		return -LX_ENOENT;

	if (node.type == PROC_LINK && !followLeaf) {
		// AT_SYMLINK_NOFOLLOW: the link itself (lrwxrwxrwx), as Linux
		return 0;
	}
	if (node.type == PROC_LINK) {
		// exe, cwd, root: the target's permissions decide; inside a
		// namespace by the object's vnode (security review of R3a)
		if (leads_out(node) && renguin_ns_active()) {
			struct vnode* object;
			uint32 flags;
			int64 result = ns_link_object(procPath, &object, &flags);
			if (result != 0)
				return result;
			if ((mode & W_OK) != 0 && (flags & RENGUIN_MNT_RDONLY) != 0) {
				vfs_put_vnode(object);
				return -LX_EROFS;
			}
			status_t status = mode != F_OK
				? vfs_access_vnode(object, mode) : B_OK;
			vfs_put_vnode(object);
			return renguin_encode(status);
		}
		if (leads_out(node)) {
			char* host;
			int64 result = link_host_path(node, &host);
			if (result != 0)
				return result;
			status_t status = _kern_access(-1, host, mode, false);
			free(host);
			return renguin_encode(status);
		}
		// fd/<n>: an open descriptor is accessible as it was opened.
		return 0;
	}
	if ((mode & 2) != 0 && !((node.kind == KIND_PID_FILE
			&& (strcmp(node.name, "oom_score_adj") == 0
				|| strcmp(node.name, "mem") == 0
				|| is_userns_file(node.name)))
			|| (node.kind == KIND_TASK_FILE
				&& strcmp(node.name, "mem") == 0)
			|| (node.kind == KIND_SYS
				&& strcmp(node.name, "user/max_user_namespaces") == 0))) {
		return -LX_EACCES;
	}
	if ((mode & 1) != 0 && node.type != PROC_DIR)
		return -LX_EACCES;
	return 0;
}


static uint64
entry_inode(const char* dirPath, const char* name)
{
	char childPath[kMaxProcPath];
	snprintf(childPath, sizeof(childPath), "%s/%s", dirPath, name);
	return path_inode(childPath);
}


bool
renguin_proc_getdents(int fd, uint64 buffer, uint64 count, int64* _result)
{
	file_descriptor* descriptor = get_dir(fd);
	if (descriptor == NULL)
		return false;
	struct Putter {
		file_descriptor* descriptor;
		~Putter() { put_fd(descriptor); }
	} putter = { descriptor };
	proc_dir* dir = (proc_dir*)descriptor->cookie;

	proc_node node;
	if (!lookup(dir->path, true, &node) || node.type != PROC_DIR) {
		*_result = 0;		// gone (the process exited): empty
		return true;
	}

	entry_list list;
	list_directory(node, list);

	MutexLocker locker(dir->lock);
	uint32 position = dir->position;
	uint8 record[sizeof(linux_dirent64) + 48];
	uint64 written = 0;
	while ((int32)position < list.count) {
		const proc_entry& entry = list.entries[position];
		size_t nameLength = strlen(entry.name);
		size_t length = (offsetof(linux_dirent64, d_name) + nameLength + 1
			+ 7) & ~(size_t)7;
		if (written + length > count)
			break;
		memset(record, 0, sizeof(record));
		linux_dirent64* dirent = (linux_dirent64*)record;
		dirent->d_ino = entry_inode(dir->path, entry.name);
		dirent->d_off = position + 1;
		dirent->d_reclen = (uint16)length;
		dirent->d_type = entry.type;
		memcpy(dirent->d_name, entry.name, nameLength + 1);
		if (renguin_copy_out(buffer + written, record, length) != B_OK) {
			*_result = -LX_EFAULT;
			return true;
		}
		written += length;
		position++;
	}
	if (written == 0 && (int32)position < list.count) {
		*_result = -LX_EINVAL;		// buffer too small for one entry
		return true;
	}
	dir->position = position;
	*_result = written;
	return true;
}


bool
renguin_proc_lseek(int fd, int64 offset, int whence, int64* _result)
{
	// Positions are entry indexes: rewinddir(), and seekdir() to a d_off
	// we handed out.
	file_descriptor* descriptor = get_dir(fd);
	if (descriptor == NULL)
		return false;
	off_t position = dir_seek(descriptor, offset, whence);
	put_fd(descriptor);
	*_result = position < 0 ? -LX_EINVAL : position;
	return true;
}


int64
renguin_proc_content_fd(const char* content, size_t size, uint64 access,
	bool closeOnExec, const struct stat* st, const char* link,
	const char* reopen, struct renguin_userns_handle* handle)
{
	return open_content(content, size, access, false, closeOnExec, st, link,
		reopen, handle);
}


struct renguin_userns_handle*
renguin_proc_userns_handle(int fd, struct file_descriptor** _descriptor)
{
	file_descriptor* descriptor = get_content(fd);
	if (descriptor == NULL)
		return NULL;
	proc_content* content = (proc_content*)descriptor->cookie;
	if (content->handle == NULL) {
		put_fd(descriptor);
		return NULL;
	}
	*_descriptor = descriptor;
	return content->handle;
}


/*!	readlink() of /proc/self/fd/<fd> for an open /proc file (into \a path),
	and the /proc path that opening the link opens again (into \a reopen,
	"" for none; may be NULL). False for any other descriptor.
*/
static bool
content_names(int fd, char* path, size_t size, char* reopen,
	size_t reopenSize)
{
	file_descriptor* descriptor = get_content(fd);
	if (descriptor == NULL)
		return false;
	proc_content* content = (proc_content*)descriptor->cookie;
	if (path != NULL)
		strlcpy(path, content->link, size);
	if (reopen != NULL)
		strlcpy(reopen, content->reopen, reopenSize);
	put_fd(descriptor);
	return true;
}


bool
renguin_proc_device(uint64 device)
{
	return device == (uint32)PROC_DEVICE || device == (uint32)SYS_DEVICE;
}


bool
renguin_proc_fstat(int fd, struct stat* st)
{
	// (an open /proc file answers fstat() itself: content_read_stat())
	char procPath[kMaxProcPath];
	if (!proc_dir_for_fd(fd, procPath, sizeof(procPath)))
		return false;
	dir_stat(procPath, st);
	return true;
}


/*!	R19 (execveat()): the Linux path of the directory open as \a fd in
	the current team, as readlink("/proc/self/fd/<fd>") says it.
*/
status_t
renguin_fd_dir_linux_path(int fd, char* path, size_t size)
{
	struct stat st;
	status_t status = vfs_read_stat(fd, NULL, false, &st, false);
	if (status != B_OK) {
		// a generated /proc or /sys directory has no vnode of its own
		char procPath[kMaxProcPath];
		if (!proc_dir_for_fd(fd, procPath, sizeof(procPath)))
			return status;
	} else if (!S_ISDIR(st.st_mode))
		return B_NOT_A_DIRECTORY;

	describe_fd(thread_get_current_thread()->team->id, fd, path, size);
	return path[0] == '/' ? B_OK : B_ENTRY_NOT_FOUND;
}


bool
renguin_proc_dir_path(int fd, char* path, size_t size)
{
	return proc_dir_for_fd(fd, path, size);
}


bool
renguin_proc_is_dir_fd(int fd)
{
	char procPath[kMaxProcPath];
	return proc_dir_for_fd(fd, procPath, sizeof(procPath));
}


/*!	batch 20 (LTP pidfd_send_signal01): the team of a /proc/<pid> directory
	descriptor, which Linux's pidfd_send_signal() takes as well as a pidfd
	(pidfd_to_pid()'s tgid_pidfd_to_pid()). B_BAD_VALUE: \a fd is not one;
	B_BAD_TEAM_ID: the team has ended.
*/
status_t
renguin_proc_dir_fd_team(int fd, team_id* _team)
{
	char procPath[kMaxProcPath];
	if (!proc_dir_for_fd(fd, procPath, sizeof(procPath)))
		return B_BAD_VALUE;
	proc_node node;
	if (!lookup(procPath, true, &node))
		return B_BAD_TEAM_ID;
	if (node.type != PROC_DIR || node.kind != KIND_PID_DIR)
		return B_BAD_VALUE;
	*_team = node.pid;
	return B_OK;
}


bool
renguin_proc_is_file_fd(int fd)
{
	file_descriptor* descriptor = get_content(fd);
	if (descriptor == NULL)
		return false;
	put_fd(descriptor);
	return true;
}


int32
renguin_proc_super_magic()
{
	return PROC_SUPER_MAGIC;
}


int64
renguin_user_proc_path(int dirfd, uint64 userPath, char* procPath,
	size_t procPathSize)
{
	char* raw = (char*)malloc(B_PATH_NAME_LENGTH);
	if (raw == NULL)
		return -LX_ENOMEM;
	ssize_t length = renguin_copy_string_in(raw, userPath, B_PATH_NAME_LENGTH);
	int64 result;
	if (length < 0)
		result = renguin_encode(length);
	else
		result = renguin_proc_path(dirfd, raw, procPath, procPathSize) ? 1 : 0;
	free(raw);
	return result;
}


//	#pragma mark - Renga: /proc for native programs


/*!	The /proc files native programs may open (Chromium R-2, R-6), relative
	to /proc with "self" or the team's own ID already removed for the
	per-process ones. Everything else stays Linux-only: native programs
	have Haiku's own interfaces for it, and each file offered here is a
	promise kept for ports.
*/
static const char* const kNativeSelfFiles[] = {
	"maps", NULL
};

static const char* const kNativeSysFiles[] = {
	"sys/fs/inotify/max_user_watches",
	"sys/fs/inotify/max_queued_events",
	NULL
};


int
renguin_native_proc_open(const char* path, int openMode)
{
	char normalized[kMaxProcPath];
	if (!normalize(path, normalized, sizeof(normalized))
		|| strncmp(normalized, PROC_ROOT "/", 6) != 0) {
		return B_ENTRY_NOT_FOUND;
	}

	const char* rest = normalized + 6;
	char own[16];
	snprintf(own, sizeof(own), "%" B_PRId32 "/",
		thread_get_current_thread()->team->id);
	bool allowed = false;
	if (strncmp(rest, "self/", 5) == 0 || strncmp(rest, own, strlen(own)) == 0) {
		const char* name = strchr(rest, '/') + 1;
		allowed = in_list(kNativeSelfFiles, name);
	} else
		allowed = in_list(kNativeSysFiles, rest);
	if (!allowed)
		return B_ENTRY_NOT_FOUND;

	if ((openMode & O_RWMASK) != O_RDONLY)
		return B_PERMISSION_DENIED;
	if ((openMode & O_DIRECTORY) != 0)
		return B_NOT_A_DIRECTORY;

	uint64 linuxFlags = LX_O_RDONLY
		| ((openMode & O_CLOEXEC) != 0 ? LX_O_CLOEXEC : 0);
	int64 result = renguin_proc_open(normalized, linuxFlags);
	if (result >= 0)
		return (int)result;
	switch (-result) {
		case LX_EACCES:
			return B_PERMISSION_DENIED;
		case LX_ENOMEM:
			return B_NO_MEMORY;
		case LX_EFAULT:
			return B_BAD_ADDRESS;
		case LX_ENOENT:
			return B_ENTRY_NOT_FOUND;
		default:
			return B_ERROR;
	}
}
