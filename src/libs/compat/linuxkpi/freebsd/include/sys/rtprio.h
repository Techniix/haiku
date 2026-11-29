/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * The part of FreeBSD's rtprio(2) interface that LinuxKPI uses: Linux's
 * sched_set_fifo() and sched_set_fifo_low() in linux/sched.h fill a
 * struct rtprio and pass it to rtp_to_pri(), which haiku/lkpi_thread.cpp
 * implements on Haiku thread priorities. Written for Renga from those uses;
 * the values are those of FreeBSD's documented interface (rtprio(2): FIFO
 * class, priorities 0 = highest to 31 = lowest). The scheduling classes
 * themselves (PRI_*) are in sys/priority.h.
 */
#ifndef _SYS_RTPRIO_H_
#define _SYS_RTPRIO_H_

#include <sys/priority.h>

/* Scheduling class for struct rtprio's type: POSIX SCHED_FIFO. */
#define RTP_PRIO_FIFO	PRI_FIFO

/* Priority range within a class (prio). */
#define RTP_PRIO_MIN	0	/* highest */
#define RTP_PRIO_MAX	31	/* lowest */

struct rtprio {
	unsigned short	type;	/* scheduling class, RTP_PRIO_* */
	unsigned short	prio;	/* RTP_PRIO_MIN to RTP_PRIO_MAX */
};

#ifdef __cplusplus
extern "C" {
#endif

struct thread;
int rtp_to_pri(struct rtprio* rtp, struct thread* td);

#ifdef __cplusplus
}
#endif

#endif	/* _SYS_RTPRIO_H_ */
