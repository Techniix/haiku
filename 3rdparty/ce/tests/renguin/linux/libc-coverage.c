/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 *
 * Renguin test (batch 19, R19 PR 1): system calls that Renguin refuses on
 * purpose, with the errno a Linux kernel gives an unprivileged program or
 * one built without the feature, and the small answers for adjtimex,
 * clock_adjtime, protection keys and I/O priorities. Written from the
 * manual pages (adjtimex(2), pkeys(7), ioprio_set(2), syslog(2)). One line
 * per part, then "ok"; a part that fails prints "FAIL: ..." and exits 1.
 *
 *  eperm     module loading, kexec, swapon, reboot, iopl, ioperm, acct,
 *            vhangup, settimeofday and clock_settime: EPERM
 *  enosys    Linux AIO, io_uring, keys, bpf, perf events, fanotify,
 *            userfaultfd, NUMA policies, the new mount API, Landlock,
 *            memfd_secret, quotactl, kcmp, process_madvise, cachestat,
 *            sysfs, ustat and modify_ldt: ENOSYS
 *  syslog    SYSLOG_ACTION_OPEN succeeds, reading the buffer is EPERM
 *  adjtimex  a read: TIME_ERROR with STA_UNSYNC and the current time; a
 *            change is EPERM; clock_adjtime on CLOCK_MONOTONIC is
 *            EOPNOTSUPP, on clock 99 EINVAL
 *  pkey      pkey_alloc ENOSPC, pkey_free EINVAL, pkey_mprotect with key
 *            -1 changes the protection like mprotect, key 1 is EINVAL
 *  ioprio    ioprio_get gives best effort level 4; best effort and idle can
 *            be set; real time is EPERM; an unknown "which" is EINVAL
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/timex.h>
#include <time.h>
#include <unistd.h>


static void
fail(const char* what, long result, int error)
{
	printf("FAIL: %s: result %ld, errno %d (%s)\n", what, result, error,
		strerror(error));
	exit(1);
}


static void
expect_errno(const char* what, long result, int wanted)
{
	if (result != -1 || errno != wanted)
		fail(what, result, errno);
}


#define CALL(...) (errno = 0, syscall(__VA_ARGS__))


int
main(void)
{
	// eperm
	expect_errno("init_module", CALL(175, NULL, 0UL, ""), EPERM);
	expect_errno("finit_module", CALL(313, 0, "", 0), EPERM);
	expect_errno("delete_module", CALL(176, "x", 0), EPERM);
	expect_errno("kexec_load", CALL(246, 0UL, 0UL, NULL, 0UL), EPERM);
	expect_errno("kexec_file_load", CALL(320, -1, -1, 0UL, "", 0UL), EPERM);
	expect_errno("swapon", CALL(167, "/x", 0), EPERM);
	expect_errno("swapoff", CALL(168, "/x"), EPERM);
	expect_errno("reboot", CALL(169, 0xfee1dead, 672274793, 0x4321fedc,
		NULL), EPERM);
	expect_errno("iopl", CALL(172, 3), EPERM);
	expect_errno("ioperm", CALL(173, 0x80UL, 1UL, 1), EPERM);
	expect_errno("acct", CALL(163, NULL), EPERM);
	expect_errno("vhangup", CALL(153), EPERM);
	struct timeval tv;
	gettimeofday(&tv, NULL);
	expect_errno("settimeofday", CALL(164, &tv, NULL), EPERM);
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	expect_errno("clock_settime", CALL(227, CLOCK_REALTIME, &ts), EPERM);
	puts("eperm");

	// enosys
	static const struct { const char* name; long number; } kNoSys[] = {
		{ "io_setup", 206 }, { "io_destroy", 207 }, { "io_getevents", 208 },
		{ "io_submit", 209 }, { "io_cancel", 210 }, { "io_pgetevents", 333 },
		{ "io_uring_setup", 425 }, { "io_uring_enter", 426 },
		{ "io_uring_register", 427 }, { "add_key", 248 },
		{ "request_key", 249 }, { "keyctl", 250 }, { "bpf", 321 },
		{ "perf_event_open", 298 }, { "fanotify_init", 300 },
		{ "fanotify_mark", 301 }, { "userfaultfd", 323 }, { "mbind", 237 },
		{ "set_mempolicy", 238 }, { "get_mempolicy", 239 },
		{ "migrate_pages", 256 }, { "move_pages", 279 },
		{ "set_mempolicy_home_node", 450 }, { "open_tree", 428 },
		{ "move_mount", 429 }, { "fsopen", 430 }, { "fsconfig", 431 },
		{ "fsmount", 432 }, { "fspick", 433 }, { "mount_setattr", 442 },
		{ "landlock_create_ruleset", 444 }, { "landlock_add_rule", 445 },
		{ "landlock_restrict_self", 446 }, { "memfd_secret", 447 },
		{ "quotactl", 179 }, { "quotactl_fd", 443 },
		{ "map_shadow_stack", 453 }, { "cachestat", 451 }, { "kcmp", 312 },
		{ "process_madvise", 440 }, { "process_mrelease", 448 },
		{ "sysctl", 156 }, { "sysfs", 139 }, { "ustat", 136 },
		{ "lookup_dcookie", 212 }, { "remap_file_pages", 216 },
		{ "modify_ldt", 154 },
	};
	for (size_t i = 0; i < sizeof(kNoSys) / sizeof(kNoSys[0]); i++)
		expect_errno(kNoSys[i].name, CALL(kNoSys[i].number, 0, 0, 0, 0, 0, 0),
			ENOSYS);
	puts("enosys");

	// syslog
	long result = CALL(103, 1, NULL, 0);
	if (result != 0)
		fail("syslog open", result, errno);
	char buffer[64];
	expect_errno("syslog read all", CALL(103, 3, buffer, sizeof(buffer)),
		EPERM);
	puts("syslog");

	// adjtimex
	struct timex timex;
	memset(&timex, 0, sizeof(timex));
	result = CALL(159, &timex);
	gettimeofday(&tv, NULL);
	if (result != TIME_ERROR || (timex.status & STA_UNSYNC) == 0
		|| timex.time.tv_sec < tv.tv_sec - 2 || timex.time.tv_sec > tv.tv_sec)
		fail("adjtimex read", result, errno);
	memset(&timex, 0, sizeof(timex));
	timex.modes = ADJ_OFFSET;
	timex.offset = 1000;
	expect_errno("adjtimex change", CALL(159, &timex), EPERM);
	memset(&timex, 0, sizeof(timex));
	result = CALL(305, CLOCK_REALTIME, &timex);
	if (result != TIME_ERROR)
		fail("clock_adjtime read", result, errno);
	expect_errno("clock_adjtime monotonic", CALL(305, CLOCK_MONOTONIC, &timex),
		EOPNOTSUPP);
	expect_errno("clock_adjtime 99", CALL(305, 99, &timex), EINVAL);
	expect_errno("adjtimex NULL", CALL(159, NULL), EFAULT);
	puts("adjtimex");

	// pkey
	expect_errno("pkey_alloc", CALL(330, 0UL, 0UL), ENOSPC);
	expect_errno("pkey_free", CALL(331, 1), EINVAL);
	long pageSize = sysconf(_SC_PAGESIZE);
	char* page = mmap(NULL, pageSize, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS,
		-1, 0);
	if (page == MAP_FAILED)
		fail("mmap", -1, errno);
	result = CALL(329, page, pageSize, PROT_READ | PROT_WRITE, -1);
	if (result != 0)
		fail("pkey_mprotect -1", result, errno);
	page[0] = 'x';
	expect_errno("pkey_mprotect 1", CALL(329, page, pageSize, PROT_READ, 1),
		EINVAL);
	puts("pkey");

	// ioprio
	result = CALL(252, 1, 0);
	if (result != ((2 << 13) | 4))
		fail("ioprio_get", result, errno);
	result = CALL(251, 1, 0, (2 << 13) | 7);
	if (result != 0)
		fail("ioprio_set best effort", result, errno);
	result = CALL(251, 1, 0, 3 << 13);
	if (result != 0)
		fail("ioprio_set idle", result, errno);
	expect_errno("ioprio_set real time", CALL(251, 1, 0, 1 << 13), EPERM);
	expect_errno("ioprio_get which 9", CALL(252, 9, 0), EINVAL);
	puts("ioprio");

	puts("ok");
	return 0;
}
