/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 *
 * R19 (system call coverage): small answers for calls that Renga has no
 * kernel feature for, where a Linux program expects more than ENOSYS.
 *
 *  adjtimex(), clock_adjtime()  read-only: the clock as an unsynchronised
 *      NTP clock (TIME_ERROR, STA_UNSYNC), as Linux reports it before any
 *      NTP daemon ran; every change is EPERM (Renga sets its own clock).
 *  ioprio_get(), ioprio_set()   Haiku has no I/O priorities: the default
 *      (best effort, level 4) is reported, the classes an unprivileged
 *      process may set (none, best effort, idle) are accepted without
 *      effect, real time is EPERM.
 *
 * Reuse (M-6): FreeBSD's Linuxulator has neither (linux_dummy.c lists
 * adjtimex and ioprio_* as unimplemented); the values follow Linux's
 * kernel/time/ntp.c (the state before the first adjustment) and
 * block/ioprio.c, written from their documentation (adjtimex(2),
 * ioprio_set(2)).
 */


#include "renguin.h"
#include "linux_defs.h"

#include <string.h>

#include <kernel.h>
#include <real_time_clock.h>


// struct timex, x86-64 layout (208 bytes)
struct linux_timex {
	uint32	modes;
	uint32	_pad0;
	int64	offset;
	int64	freq;
	int64	maxerror;
	int64	esterror;
	int32	status;
	uint32	_pad1;
	int64	constant;
	int64	precision;
	int64	tolerance;
	int64	time_sec;
	int64	time_usec;
	int64	tick;
	int64	ppsfreq;
	int64	jitter;
	int32	shift;
	uint32	_pad2;
	int64	stable;
	int64	jitcnt;
	int64	calcnt;
	int64	errcnt;
	int64	stbcnt;
	int32	tai;
	int32	_reserved[11];
};
static_assert(sizeof(linux_timex) == 208, "struct timex is 208 bytes");

#define LX_ADJ_OFFSET_SS_READ	0xa001
#define LX_STA_UNSYNC			0x0040
#define LX_TIME_ERROR			5
#define LX_NTP_PHASE_LIMIT		16000000	// maxerror/esterror, in us
#define LX_MAXFREQ_SCALED		(500LL << 16)	// 500 ppm

#define LX_IOPRIO_WHO_PROCESS	1
#define LX_IOPRIO_WHO_USER		3
#define LX_IOPRIO_CLASS_NONE	0
#define LX_IOPRIO_CLASS_RT		1
#define LX_IOPRIO_CLASS_BE		2
#define LX_IOPRIO_CLASS_IDLE	3
#define LX_IOPRIO_CLASS_SHIFT	13
#define LX_IOPRIO_DEFAULT		((LX_IOPRIO_CLASS_BE << LX_IOPRIO_CLASS_SHIFT) | 4)


int64
renguin_sys_adjtimex(int32 clock, uint64 userTimex)
{
	// clock_adjtime(): CLOCK_REALTIME only; other valid clocks have no
	// adjustment (EOPNOTSUPP), unknown ones are EINVAL.
	if (clock != LINUX_CLOCK_REALTIME_ID)
		return clock >= 0 && clock <= 11 ? -LX_EOPNOTSUPP : -LX_EINVAL;

	linux_timex timex;
	if (userTimex == 0 || !IS_USER_ADDRESS((addr_t)userTimex)
		|| user_memcpy(&timex, (void*)(addr_t)userTimex, sizeof(timex))
			!= B_OK) {
		return -LX_EFAULT;
	}
	if (timex.modes != 0 && timex.modes != LX_ADJ_OFFSET_SS_READ)
		return -LX_EPERM;

	bigtime_t now = real_time_clock_usecs();
	memset(&timex, 0, sizeof(timex));
	timex.maxerror = LX_NTP_PHASE_LIMIT;
	timex.esterror = LX_NTP_PHASE_LIMIT;
	timex.status = LX_STA_UNSYNC;
	timex.constant = 2;
	timex.precision = 1;
	timex.tolerance = LX_MAXFREQ_SCALED;
	timex.time_sec = now / 1000000;
	timex.time_usec = now % 1000000;
	timex.tick = 10000;		// 1/USER_HZ, in us
	if (user_memcpy((void*)(addr_t)userTimex, &timex, sizeof(timex)) != B_OK)
		return -LX_EFAULT;

	return LX_TIME_ERROR;
}


/*!	ioprio_get() with \a ioprio -1, ioprio_set() otherwise. Who is not
	looked up: every process and user has the default.
*/
int64
renguin_sys_ioprio(int32 which, int32 who, int32 ioprio)
{
	if (which < LX_IOPRIO_WHO_PROCESS || which > LX_IOPRIO_WHO_USER
		|| who < 0)
		return -LX_EINVAL;

	if (ioprio == -1)
		return LX_IOPRIO_DEFAULT;

	int32 ioClass = (ioprio >> LX_IOPRIO_CLASS_SHIFT) & 0x7;
	int32 level = ioprio & ((1 << LX_IOPRIO_CLASS_SHIFT) - 1);
	switch (ioClass) {
		case LX_IOPRIO_CLASS_NONE:
		case LX_IOPRIO_CLASS_IDLE:
			return 0;
		case LX_IOPRIO_CLASS_BE:
			return level < 8 ? 0 : -LX_EINVAL;
		case LX_IOPRIO_CLASS_RT:
			return level < 8 ? -LX_EPERM : -LX_EINVAL;
		default:
			return -LX_EINVAL;
	}
}
