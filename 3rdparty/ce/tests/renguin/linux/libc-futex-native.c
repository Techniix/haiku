/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * Renguin test helper (batch 18, R16 PR 3): the Linux side of the native
 * futex_test's linux_waits and linux_wakes checks
 * (3rdparty/ce/tests/posix_compat/futex_test.cpp). Native and Linux
 * programs share futexes in shared memory: both are keyed by the memory
 * object and the offset.
 *
 *  libc-futex-native wait <file>  maps the file and waits (shared FUTEX_WAIT,
 *                                 10 s) on its first word while it is 0;
 *                                 exits 0 when woken
 *  libc-futex-native wake <file>  maps the file and wakes (shared
 *                                 FUTEX_WAKE) the waiter on its second word,
 *                                 retrying for 10 s until one is found;
 *                                 exits 0 when it woke one
 *
 * Not listed in expected.txt: futex_test runs it.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

int
main(int argc, char** argv)
{
	if (argc != 3)
		return 2;
	int fd = open(argv[2], O_RDWR);
	if (fd < 0)
		return 3;
	uint32_t* word = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED,
		fd, 0);
	if (word == MAP_FAILED)
		return 4;

	if (strcmp(argv[1], "wait") == 0) {
		struct timespec timeout = { 10, 0 };
		long result = syscall(SYS_futex, &word[0], FUTEX_WAIT, 0, &timeout,
			NULL, 0);
		if (result != 0) {
			printf("wait: %ld, errno %d\n", result, errno);
			return 5;
		}
		return 0;
	}

	if (strcmp(argv[1], "wake") == 0) {
		for (int i = 0; i < 10000; i++) {
			long woken = syscall(SYS_futex, &word[1], FUTEX_WAKE, 1, NULL,
				NULL, 0);
			if (woken == 1)
				return 0;
			if (woken < 0) {
				printf("wake: errno %d\n", errno);
				return 6;
			}
			usleep(1000);
		}
		printf("wake: nobody waited\n");
		return 7;
	}
	return 2;
}
