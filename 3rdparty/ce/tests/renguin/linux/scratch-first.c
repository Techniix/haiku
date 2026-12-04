/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * libc-scratch's first-call probe (PR #102 review, finding 1): no C
 * library, so that its very first system call is the one under test.
 * libc-scratch execs it with DISABLE_ASLR=1, so the team's kernel-only
 * window, made by its first call that needs scratch space, lies at
 * 0x7a0000000000 (usermem.cpp's kScratchWindowBase) with slot 0 at its
 * start. The first call is a getcwd() into slot 0.
 * Exit 0: EFAULT; 1: the call wrote there; 2: another error.
 * Not in expected.txt: run only by libc-scratch (window).
 */

#include "sys.h"

#define LX_EFAULT 14

int
check_main(int argc, char** argv)
{
	(void)argc;
	(void)argv;
	i64 result = sys2(SYS_getcwd, 0x7a0000010000L, 256);
	if (result == -LX_EFAULT)
		return 0;
	return result > 0 ? 1 : 2;
}
