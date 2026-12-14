/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


/*!	futex() (Renga, R16 PR 3): the user API of the kernel's futexes
	(src/system/kernel/locks/futex.cpp), with Linux's shape and semantics.
	See 3rdparty/ce/PORTING.md, "futex()".
*/


#include <sys/futex.h>

#include <errno.h>

#include <errno_private.h>
#include <syscalls.h>


int
futex(uint32_t* address, int op, uint32_t value,
	const struct timespec* timeout, uint32_t* address2, uint32_t value3)
{
	int result = _kern_futex((uint32*)address, op, value, timeout,
		(uint32*)address2, value3);
	if (result < 0) {
		__set_errno(result);
		return -1;
	}
	return result;
}
