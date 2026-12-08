/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * futex() (Renga, batch 18, R16 PR 3; roadmap F-27): a fast user-space
 * lock primitive with Linux's shape and semantics, for ports written
 * against Linux's futex(2) (Mesa, Wine and others). In libroot. Futexes are
 * shared with Renguin's Linux programs in shared memory. See
 * 3rdparty/ce/PORTING.md, "futex()".
 */
#ifndef _SYS_FUTEX_H
#define _SYS_FUTEX_H


#include <features.h>

#if !defined(_POSIX_C_SOURCE) || defined(_DEFAULT_SOURCE) \
	|| defined(_GNU_SOURCE)

#include <stdint.h>
#include <sys/cdefs.h>
#include <time.h>


/* operations (the same numbers as Linux's) */
#define FUTEX_WAIT				0
#define FUTEX_WAKE				1
#define FUTEX_REQUEUE			3
#define FUTEX_CMP_REQUEUE		4
#define FUTEX_WAIT_BITSET		9
#define FUTEX_WAKE_BITSET		10

/* flags, or'ed into the operation */
#define FUTEX_PRIVATE_FLAG		128
#define FUTEX_CLOCK_REALTIME	256

#define FUTEX_WAIT_PRIVATE			(FUTEX_WAIT | FUTEX_PRIVATE_FLAG)
#define FUTEX_WAKE_PRIVATE			(FUTEX_WAKE | FUTEX_PRIVATE_FLAG)
#define FUTEX_REQUEUE_PRIVATE		(FUTEX_REQUEUE | FUTEX_PRIVATE_FLAG)
#define FUTEX_CMP_REQUEUE_PRIVATE	(FUTEX_CMP_REQUEUE | FUTEX_PRIVATE_FLAG)
#define FUTEX_WAIT_BITSET_PRIVATE	(FUTEX_WAIT_BITSET | FUTEX_PRIVATE_FLAG)
#define FUTEX_WAKE_BITSET_PRIVATE	(FUTEX_WAKE_BITSET | FUTEX_PRIVATE_FLAG)

#define FUTEX_BITSET_MATCH_ANY	0xffffffff


__BEGIN_DECLS


/* Returns what Linux's futex(2) returns (the number of waiters woken, or
   woken and requeued; 0 for a wait that was woken), or -1 with errno set.
   For FUTEX_REQUEUE and FUTEX_CMP_REQUEUE, the number of waiters to move
   is passed as \a timeout, as in Linux. */
int		futex(uint32_t* uaddr, int op, uint32_t val,
			const struct timespec* timeout, uint32_t* uaddr2, uint32_t val3);


__END_DECLS

#endif	/* !_POSIX_C_SOURCE || _DEFAULT_SOURCE || _GNU_SOURCE */


#endif	/* _SYS_FUTEX_H */
