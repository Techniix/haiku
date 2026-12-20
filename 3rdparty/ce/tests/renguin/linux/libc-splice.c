/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 *
 * Renguin test (batch 19, R19 PR 4): splice, tee and vmsplice (calls 275,
 * 276, 278), which Renguin does by copying. Written from splice(2), tee(2)
 * and vmsplice(2). One line per part, then "ok"; a part that fails prints
 * "FAIL: ..." and exits 1. An alarm ends a run that hangs.
 *
 *  to_pipe    a file at an offset into a pipe: the bytes arrive, the
 *             offset advances, the file position does not move
 *  from_pipe  a pipe into a file at an offset: what the pipe held (one
 *             read; the call does not wait for more)
 *  errors     no pipe EINVAL, an offset on a pipe ESPIPE, both ends on one
 *             pipe EINVAL, an unknown flag EINVAL, a closed fd EBADF
 *  vmsplice   into a pipe's write end and from its read end; a file is
 *             EBADF
 *  tee        two pipes: ENOSYS (no pipe buffers to share); a file EINVAL
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <unistd.h>


static void
fail(const char* what)
{
	printf("FAIL: %s: errno %d (%s)\n", what, errno, strerror(errno));
	exit(1);
}


#define EXPECT_ERRNO(what, call, wanted) \
	do { \
		errno = 0; \
		if ((call) != -1 || errno != (wanted)) \
			fail(what); \
	} while (0)


int
main(void)
{
	alarm(30);
	char path[] = "/tmp/splice-XXXXXX";
	int file = mkstemp(path);
	if (file < 0)
		fail("mkstemp");
	unlink(path);
	if (write(file, "hello world", 11) != 11)
		fail("write file");

	int pipeFDs[2];
	if (pipe(pipeFDs) != 0)
		fail("pipe");

	// to_pipe
	off_t before = lseek(file, 0, SEEK_CUR);
	loff_t offset = 6;
	ssize_t moved = splice(file, &offset, pipeFDs[1], NULL, 5, 0);
	char buffer[64] = { 0 };
	if (moved != 5 || offset != 11 || lseek(file, 0, SEEK_CUR) != before
		|| read(pipeFDs[0], buffer, sizeof(buffer)) != 5
		|| memcmp(buffer, "world", 5) != 0) {
		printf("FAIL: to_pipe: moved %zd, offset %lld\n", moved,
			(long long)offset);
		return 1;
	}
	puts("to_pipe");

	// from_pipe
	if (write(pipeFDs[1], "abc", 3) != 3)
		fail("write pipe");
	offset = 0;
	moved = splice(pipeFDs[0], NULL, file, &offset, 100, 0);
	memset(buffer, 0, sizeof(buffer));
	if (moved != 3 || offset != 3 || pread(file, buffer, 11, 0) != 11
		|| memcmp(buffer, "abclo world", 11) != 0) {
		printf("FAIL: from_pipe: moved %zd, offset %lld, file \"%s\"\n",
			moved, (long long)offset, buffer);
		return 1;
	}
	puts("from_pipe");

	// errors
	int other = open("/proc/self/exe", O_RDONLY);
	EXPECT_ERRNO("no pipe", splice(file, NULL, other, NULL, 1, 0), EINVAL);
	offset = 0;
	EXPECT_ERRNO("offset on a pipe",
		splice(pipeFDs[0], &offset, file, NULL, 1, 0), ESPIPE);
	EXPECT_ERRNO("one pipe", splice(pipeFDs[0], NULL, pipeFDs[1], NULL, 1, 0),
		EINVAL);
	EXPECT_ERRNO("unknown flag",
		splice(file, NULL, pipeFDs[1], NULL, 1, 0x100), EINVAL);
	EXPECT_ERRNO("closed fd", splice(999, NULL, pipeFDs[1], NULL, 1, 0),
		EBADF);
	puts("errors");

	// vmsplice
	struct iovec vector = { (void*)"xyz", 3 };
	if (vmsplice(pipeFDs[1], &vector, 1, 0) != 3)
		fail("vmsplice write end");
	memset(buffer, 0, sizeof(buffer));
	vector.iov_base = buffer;
	vector.iov_len = sizeof(buffer);
	if (vmsplice(pipeFDs[0], &vector, 1, 0) != 3
		|| memcmp(buffer, "xyz", 3) != 0)
		fail("vmsplice read end");
	EXPECT_ERRNO("vmsplice file", vmsplice(file, &vector, 1, 0), EBADF);
	puts("vmsplice");

	// tee
	int second[2];
	if (pipe(second) != 0)
		fail("second pipe");
	EXPECT_ERRNO("tee pipes", tee(pipeFDs[0], second[1], 1, SPLICE_F_NONBLOCK),
		ENOSYS);
	EXPECT_ERRNO("tee file", tee(file, second[1], 1, 0), EINVAL);
	puts("tee");

	puts("ok");
	return 0;
}
