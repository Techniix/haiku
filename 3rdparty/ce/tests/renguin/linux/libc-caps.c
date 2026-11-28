/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 *
 * capget() and capset() under Renguin (static glibc program; batch 16).
 * Linux Chromium's zygote forks every child with
 * sandbox::Credentials::ForkAndDropCapabilitiesInChild(), which drops all
 * capabilities with capset() and CHECKs the result, also with
 * --no-sandbox; on ENOSYS each child died at once ("credentials.cc:365
 * Check failed: Function not implemented") and the browser never got the
 * child's ping. Haiku has no capabilities: a normal user has none, root
 * all of them. One line per part that worked, then "ok".
 *
 *  version   an unknown header version is EINVAL and the header then
 *            names version 3; a NULL data pointer only asks for it
 *  get       capget() for this process (pid 0 and its own pid): none for
 *            a normal user, the full set for root
 *  drop      capset() to the set capget() reported succeeds, also with
 *            bits above CAP_LAST_CAP set (ignored, as Linux masks them);
 *            then to the empty set, after which capget() reports none
 *            (also for root: the drop is remembered) and raising
 *            CAP_SYS_ADMIN again is EPERM
 *  raise     a normal user cannot raise CAP_SYS_ADMIN (EPERM)
 *  other     capset() for another process is EPERM; capget() for a
 *            process that does not exist is ESRCH
 *  fork      a forked child drops all capabilities, as the zygote's
 *            children do
 */

#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>


#define CHECK(condition, ...) \
	do { \
		if (!(condition)) { \
			printf("FAIL %s:%d: ", __func__, __LINE__); \
			printf(__VA_ARGS__); \
			printf(" (errno %d %s)\n", errno, strerror(errno)); \
			exit(1); \
		} \
	} while (0)

#define VERSION_1	0x19980330
#define VERSION_3	0x20080522
#define CAP_SYS_ADMIN	21

struct header {
	uint32_t	version;
	int			pid;
};

struct data {
	uint32_t	effective;
	uint32_t	permitted;
	uint32_t	inheritable;
};


static long
capget(struct header* header, struct data* data)
{
	return syscall(SYS_capget, header, data);
}


static long
capset(struct header* header, const struct data* data)
{
	return syscall(SYS_capset, header, data);
}


static void
test_version(void)
{
	struct header header = { 0x12345678, 0 };
	struct data data[2];
	errno = 0;
	CHECK(capget(&header, data) == -1 && errno == EINVAL,
		"unknown version accepted");
	CHECK(header.version == VERSION_3, "preferred version 0x%x",
		header.version);
	header.version = 0;
	CHECK(capget(&header, NULL) == 0 && header.version == VERSION_3,
		"probe with NULL data: version 0x%x", header.version);
	printf("version\n");
}


static void
test_get(void)
{
	uint32_t want = geteuid() == 0 ? 0xffffffff : 0;
	int pids[] = { 0, getpid() };
	for (int i = 0; i < 2; i++) {
		struct header header = { VERSION_3, pids[i] };
		struct data data[2];
		memset(data, 0xa5, sizeof(data));
		CHECK(capget(&header, data) == 0, "capget pid %d", pids[i]);
		CHECK(data[0].effective == want && data[0].permitted == want
			&& data[0].inheritable == 0, "pid %d: effective 0x%x permitted "
			"0x%x inheritable 0x%x, want 0x%x", pids[i], data[0].effective,
			data[0].permitted, data[0].inheritable, want);
		// the upper word: the capabilities above 31 (CAP_LAST_CAP 40)
		uint32_t wantHigh = geteuid() == 0 ? 0x1ff : 0;
		CHECK(data[1].effective == wantHigh && data[1].permitted == wantHigh
			&& data[1].inheritable == 0, "pid %d: upper effective 0x%x "
			"permitted 0x%x, want 0x%x", pids[i], data[1].effective,
			data[1].permitted, wantHigh);
	}
	// version 1 has one word
	struct header header = { VERSION_1, 0 };
	struct data data;
	CHECK(capget(&header, &data) == 0, "capget version 1");
	printf("get\n");
}


static void
test_drop(void)
{
	struct header header = { VERSION_3, 0 };
	struct data data[2];
	CHECK(capget(&header, data) == 0, "capget");
	CHECK(capset(&header, data) == 0, "capset to the reported set");
	// bits above CAP_LAST_CAP (40): masked, not refused
	data[1].effective |= 0x80000000u;
	data[1].permitted |= 0x80000000u;
	CHECK(capset(&header, data) == 0, "capset with bit 63");
	memset(data, 0, sizeof(data));
	header.version = VERSION_3;
	header.pid = 0;
	CHECK(capset(&header, data) == 0, "capset to nothing");
	memset(data, 0xa5, sizeof(data));
	CHECK(capget(&header, data) == 0, "capget after the drop");
	CHECK(data[0].effective == 0 && data[0].permitted == 0
		&& data[1].effective == 0 && data[1].permitted == 0,
		"after dropping all: effective 0x%x/0x%x permitted 0x%x/0x%x",
		data[0].effective, data[1].effective, data[0].permitted,
		data[1].permitted);
	memset(data, 0, sizeof(data));
	data[0].effective = data[0].permitted = 1u << CAP_SYS_ADMIN;
	errno = 0;
	CHECK(capset(&header, data) == -1 && errno == EPERM,
		"raised CAP_SYS_ADMIN after dropping it");
	printf("drop\n");
}


static void
test_raise(void)
{
	if (geteuid() != 0) {
		struct header header = { VERSION_3, 0 };
		struct data data[2];
		memset(data, 0, sizeof(data));
		data[0].effective = data[0].permitted = 1u << CAP_SYS_ADMIN;
		errno = 0;
		CHECK(capset(&header, data) == -1 && errno == EPERM,
			"raising CAP_SYS_ADMIN allowed");
	}
	printf("raise\n");
}


static void
test_other(void)
{
	pid_t child = fork();
	CHECK(child >= 0, "fork");
	if (child == 0) {
		pause();
		_exit(0);
	}
	struct header header = { VERSION_3, child };
	struct data data[2];
	memset(data, 0, sizeof(data));
	errno = 0;
	CHECK(capset(&header, data) == -1 && errno == EPERM,
		"capset for another process");
	kill(child, SIGKILL);
	waitpid(child, NULL, 0);
	header.version = VERSION_3;
	header.pid = 999999999;
	errno = 0;
	CHECK(capget(&header, data) == -1 && errno == ESRCH,
		"capget for a missing process");
	printf("other\n");
}


static void
test_fork(void)
{
	pid_t child = fork();
	CHECK(child >= 0, "fork");
	if (child == 0) {
		struct header header = { VERSION_3, 0 };
		struct data data[2];
		memset(data, 0, sizeof(data));
		_exit(capset(&header, data) == 0 ? 0 : 1);
	}
	int status;
	CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status)
		&& WEXITSTATUS(status) == 0, "child's capset, status 0x%x", status);
	printf("fork\n");
}


int
main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	test_version();
	test_get();
	test_drop();
	test_raise();
	test_other();
	test_fork();
	printf("ok\n");
	return 0;
}
