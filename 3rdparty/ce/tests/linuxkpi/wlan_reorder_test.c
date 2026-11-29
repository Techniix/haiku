/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	The mt7921e driver's A-MPDU receive reordering (mt76 agg-rx.c, roadmap
	F-34), without a Wi-Fi card: the driver's own source is compiled here
	against small stand-ins for the Linux interfaces it uses (lists, locks,
	jiffies, delayed work), and synthetic MPDU sequences are fed through
	mt76_rx_aggr_reorder() on a simulated clock (1 ms steps, HZ 1000).

	  wlan_reorder.in_order      frames in sequence pass straight through
	  wlan_reorder.swapped       pairs out of order: released in order as
	                             soon as the gap is filled
	  wlan_reorder.timeout_busy  a lost frame in slow traffic: the frames
	                             behind it are released in order once the
	                             reorder timeout passes (100 ms for best
	                             effort), never later than 103 ms. Before
	                             Renga's fix the reorder work was re-armed
	                             for a whole timeout after each run, so
	                             frames waited up to ~200 ms (the
	                             maintainer's 264 ms loaded ping)
	  wlan_reorder.timeout_idle  a lost frame and then no traffic: the
	                             frames behind it still leave on time
	  wlan_reorder.timeout_race  as timeout_busy, but a frame is buffered by
	                             the RX path while the reorder work runs
	                             (between its unlock and its re-arm): the
	                             work's shorter re-arm still wins (it was
	                             ignored, 200 ms)
	  wlan_reorder.bar           a block-ack request moves the window and
	                             releases the waiting frames at once
	  wlan_reorder.window        a gap with fast traffic: the window move
	                             releases frames before the timeout
	  wlan_reorder.drops         a retransmission of a delivered frame and
	                             a second copy of a waiting one are dropped
	  wlan_reorder.lossy         3000 frames with 2 % loss and local
	                             reordering: every frame that arrived is
	                             delivered once, in order, within 103 ms
	  wlan_reorder.counters      the counters for "lkpictl wifi-stats"
	                             (wlan.reorder.*) match what happened

	Builds on a Linux host as well (gcc -std=gnu11 wlan_reorder_test.c),
	which is how the timeout checks were shown failing on the old agg-rx.c
	(timeout_busy, timeout_idle and lossy: 200, 200 and 149 ms).
*/

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


#define SUITE "wlan_reorder"

static int sFailures = 0;

static void
report(const char *name, bool pass, const char *format, ...)
{
	char detail[320];
	va_list args;
	va_start(args, format);
	vsnprintf(detail, sizeof(detail), format, args);
	va_end(args);
	printf("CE-TEST %s.%s %s %s\n", SUITE, name, pass ? "PASS" : "FAIL",
	    detail);
	fflush(stdout);
	if (!pass)
		sFailures++;
}


/* #pragma mark - stand-ins for what agg-rx.c uses from Linux and mt76.h */

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
typedef uint16_t __le16;

#define HZ	1000
static unsigned long jiffies;

#define BIT(n)			(1U << (n))
#define EXPORT_SYMBOL_GPL(x)
#define __rcu
#define le16_to_cpu(x)		(x)
#define time_after32(a, b)	((s32)((u32)(b) - (u32)(a)) < 0)
#define container_of(p, type, member) \
	((type *)((char *)(p) - offsetof(type, member)))

#define rcu_read_lock()		do { } while (0)
#define rcu_read_unlock()	do { } while (0)
#define local_bh_disable()	do { } while (0)
#define local_bh_enable()	do { } while (0)
#define rcu_dereference(p)	(p)
#define rcu_assign_pointer(p, v)	((p) = (v))
#define rcu_replace_pointer(p, v, c) \
	({ __typeof__(p) _old = (p); (p) = (v); _old; })
#define lockdep_is_held(m)	1
#define kfree_rcu(p, field)	free(p)
#define kzalloc_flex(obj, field, n) \
	calloc(1, sizeof(obj) + (n) * sizeof((obj).field[0]))

typedef struct { int unused; } spinlock_t;
#define spin_lock_init(l)	do { } while (0)
#define spin_lock(l)		do { } while (0)
/* the reorder work's unlock: where the RX path can come in (race test) */
static void (*sUnlockHook)(void);
#define spin_unlock(l)		do { if (sUnlockHook != NULL) sUnlockHook(); } \
				while (0)
#define spin_lock_bh(l)		do { } while (0)
#define spin_unlock_bh(l)	do { } while (0)

struct rcu_head { int unused; };

struct work_struct {
	void (*func)(struct work_struct *);
	void *work_queue;
};

struct delayed_work {
	struct work_struct work;
	unsigned long expires;
	bool pending;
};

#define INIT_DELAYED_WORK(dw, fn) \
	do { (dw)->work.func = (fn); (dw)->pending = false; } while (0)

/* LinuxKPI's queue_delayed_work(): a pending work is left as it is. */
static void
ieee80211_queue_delayed_work(void *hw, struct delayed_work *dw,
    unsigned long delay)
{
	(void)hw;
	if (dw->pending)
		return;
	dw->pending = true;
	dw->expires = jiffies + delay;
}

/* mod_delayed_work(): (re)arms whatever the state */
#define mod_delayed_work(wq, dw, delay) \
	((void)(wq), (dw)->pending = true, (dw)->expires = jiffies + (delay))

static void
cancel_delayed_work_sync(struct delayed_work *dw)
{
	dw->pending = false;
}

struct sk_buff {
	struct sk_buff *next, *prev;
	unsigned char *data;
	unsigned char payload[32];
	u16 seqno;
	int frame;		/* the test's own numbering, across wraps */
	unsigned long arrived;
	_Alignas(8) unsigned char cb[64];
};

struct sk_buff_head {
	struct sk_buff *next, *prev;
	u32 qlen;
};

static void
__skb_queue_head_init(struct sk_buff_head *list)
{
	list->next = list->prev = (struct sk_buff *)list;
	list->qlen = 0;
}

static void
__skb_queue_tail(struct sk_buff_head *list, struct sk_buff *skb)
{
	struct sk_buff *last = list->prev;

	skb->next = (struct sk_buff *)list;
	skb->prev = last;
	last->next = skb;
	list->prev = skb;
	list->qlen++;
}

static void
__skb_unlink(struct sk_buff *skb, struct sk_buff_head *list)
{
	skb->prev->next = skb->next;
	skb->next->prev = skb->prev;
	skb->next = skb->prev = NULL;
	list->qlen--;
}

static struct sk_buff *
__skb_dequeue(struct sk_buff_head *list)
{
	struct sk_buff *skb = list->next;

	if (skb == (struct sk_buff *)list)
		return NULL;
	__skb_unlink(skb, list);
	return skb;
}

#define IEEE80211_NUM_TIDS			16
#define IEEE80211_QOS_CTL_TID_MASK		0x000f
#define IEEE80211_QOS_CTL_ACK_POLICY_MASK	0x0060
#define IEEE80211_QOS_CTL_ACK_POLICY_NOACK	0x0020
#define RX_FLAG_DUP_VALIDATED			BIT(20)
#define RX_FLAG_8023				BIT(29)
#define IEEE80211_SN_MASK			0x0fff
#define IEEE80211_SEQ_TO_SN(seq)		(((seq) >> 4) & IEEE80211_SN_MASK)

static bool
ieee80211_sn_less(u16 sn1, u16 sn2)
{
	return ((sn1 - sn2) & IEEE80211_SN_MASK) > 0x0800;
}

static u16
ieee80211_sn_inc(u16 sn)
{
	return (sn + 1) & IEEE80211_SN_MASK;
}

static u16
ieee80211_sn_sub(u16 sn1, u16 sn2)
{
	return (sn1 - sn2) & IEEE80211_SN_MASK;
}

struct ieee80211_bar {
	__le16 frame_control;
	__le16 duration;
	u8 ra[6];
	u8 ta[6];
	__le16 control;
	__le16 start_seq_num;
};

static bool
ieee80211_is_ctl(__le16 fc)
{
	return (fc & 0x000c) == 0x0004;
}

static bool
ieee80211_is_back_req(__le16 fc)
{
	return (fc & 0x00fc) == 0x0084;
}

struct ieee80211_sta { int unused; };
struct mt76_rx_tid;

struct mt76_wcid {
	struct mt76_rx_tid *aggr[IEEE80211_NUM_TIDS];
	struct mt76_wcid *def_wcid;
	bool sta;
};

struct mt76_dev {
	void *hw;
	int mutex;
};

struct mt76_rx_status {
	struct mt76_wcid *wcid;
	u32 reorder_time;
	u8 aggr:1;
	u8 qos_ctl;
	u16 seqno;
	u32 flag;
};

struct mt76_rx_tid {
	struct rcu_head rcu_head;
	struct mt76_dev *dev;
	spinlock_t lock;
	struct delayed_work reorder_work;
	u16 id;
	u16 head;
	u16 size;
	u16 nframes;
	u8 num;
	u8 started:1, stopped:1, timer_pending:1;
	struct sk_buff *reorder_buf[];
};

static struct ieee80211_sta sStation;

static struct ieee80211_sta *
wcid_to_sta(struct mt76_wcid *wcid)
{
	return wcid != NULL && wcid->sta ? &sStation : NULL;
}

static void *
mt76_skb_get_hdr(struct sk_buff *skb)
{
	return skb->data;
}


/* #pragma mark - what the test records */

#define MAX_FRAMES	4096

static long sReleasedAt[MAX_FRAMES];	/* by frame number, -1: not yet */
static int sReleasedCount, sOrderErrors, sDuplicates, sDropped;
static int sLastSeq = -1;
static long sMaxHold;
static unsigned sEvents[8];
static unsigned long sHeldMs;

/* agg-rx.c reports its counters through this (lkpi_perf_reorder() in the
 * kernel). */
#define RENGA_REORDER(event, held_ms) \
	do { if ((event) >= 0 && (event) < 8) sEvents[(event)]++; \
		if ((event) >= 1 && (event) <= 4) sHeldMs += (held_ms); } while (0)

static void
dev_kfree_skb(struct sk_buff *skb)
{
	sDropped++;
	free(skb);
}

static void
record_release(struct sk_buff *skb)
{
	int frame = skb->frame;
	long hold = (long)(jiffies - skb->arrived);

	if (skb->data != skb->payload) {
		/* a BAR, passed on as it is */
		free(skb);
		return;
	}
	if (frame >= 0 && frame < MAX_FRAMES) {
		if (sReleasedAt[frame] >= 0)
			sDuplicates++;
		sReleasedAt[frame] = (long)jiffies;
	}
	if (sLastSeq >= 0 && frame <= sLastSeq)
		sOrderErrors++;
	sLastSeq = frame;
	if (hold > sMaxHold)
		sMaxHold = hold;
	sReleasedCount++;
	free(skb);
}

static void
mt76_rx_complete(struct mt76_dev *dev, struct sk_buff_head *frames,
    void *napi)
{
	struct sk_buff *skb;

	(void)dev;
	(void)napi;
	while ((skb = __skb_dequeue(frames)) != NULL)
		record_release(skb);
}


/* The driver's code under test (its exported functions, from mt76.h). */
void mt76_rx_aggr_reorder(struct sk_buff *skb, struct sk_buff_head *frames);
int mt76_rx_aggr_start(struct mt76_dev *dev, struct mt76_wcid *wcid,
    u8 tidno, u16 ssn, u16 size);
void mt76_rx_aggr_stop(struct mt76_dev *dev, struct mt76_wcid *wcid,
    u8 tidno);
#define __MT76_H	/* agg-rx.c's own include is replaced by the above */
#include "../../../../src/add-ons/kernel/drivers/network/wlan/mt7921e/imported/mt76/agg-rx.c"

#ifndef RENGA_REORDER_BUFFERED
/* an agg-rx.c without the counters (the old one, built on the host) */
#define RENGA_REORDER_BUFFERED	0
#define RENGA_REORDER_IN_ORDER	1
#define RENGA_REORDER_TIMEOUT	2
#define RENGA_REORDER_WINDOW	3
#define RENGA_REORDER_BAR	4
#define RENGA_REORDER_LOST	5
#define RENGA_REORDER_DROP_OLD	6
#define RENGA_REORDER_DROP_DUP	7
#endif


/* #pragma mark - the simulation */

static struct mt76_dev sDevice;
static struct mt76_wcid sWcid;

static void
reset(void)
{
	int i;

	for (i = 0; i < MAX_FRAMES; i++)
		sReleasedAt[i] = -1;
	sReleasedCount = sOrderErrors = sDuplicates = sDropped = 0;
	sLastSeq = -1;
	sMaxHold = 0;
}

static void
start_session(u16 ssn)
{
	sWcid.sta = true;
	mt76_rx_aggr_start(&sDevice, &sWcid, 0, ssn, 64);
}

static void
stop_session(void)
{
	mt76_rx_aggr_stop(&sDevice, &sWcid, 0);
}

/* Runs the reorder work when it is due, as the work queue would. */
static void
run_work(void)
{
	struct mt76_rx_tid *tid = sWcid.aggr[0];

	if (tid != NULL && tid->reorder_work.pending
	    && (long)(jiffies - tid->reorder_work.expires) >= 0) {
		tid->reorder_work.pending = false;
		tid->reorder_work.work.func(&tid->reorder_work.work);
	}
}

static void
advance(unsigned long ms)
{
	while (ms-- > 0) {
		jiffies++;
		run_work();
	}
}

static void
receive_frame(u16 seqno, int frame)
{
	struct sk_buff *skb = calloc(1, sizeof(*skb));
	struct mt76_rx_status *status = (struct mt76_rx_status *)skb->cb;
	struct sk_buff_head frames;

	skb->data = skb->payload;
	skb->seqno = seqno;
	skb->frame = frame;
	skb->arrived = jiffies;
	status->wcid = &sWcid;
	status->aggr = 1;
	status->qos_ctl = 0;	/* TID 0, normal ack */
	status->seqno = seqno;

	__skb_queue_head_init(&frames);
	mt76_rx_aggr_reorder(skb, &frames);
	mt76_rx_complete(&sDevice, &frames, NULL);
}

static void
receive(u16 seqno)
{
	receive_frame(seqno, seqno);
}

static void
receive_bar(u16 ssn)
{
	struct sk_buff *skb = calloc(1, sizeof(*skb));
	struct mt76_rx_status *status = (struct mt76_rx_status *)skb->cb;
	struct ieee80211_bar *bar = (struct ieee80211_bar *)malloc(sizeof(*bar));
	struct sk_buff_head frames;

	memset(bar, 0, sizeof(*bar));
	bar->frame_control = 0x0084;
	bar->control = 0 << 12;		/* TID 0 */
	bar->start_seq_num = ssn << 4;
	skb->data = (unsigned char *)bar;
	skb->arrived = jiffies;
	status->wcid = &sWcid;
	status->aggr = 0;

	__skb_queue_head_init(&frames);
	mt76_rx_aggr_reorder(skb, &frames);
	while ((skb = __skb_dequeue(&frames)) != NULL) {
		if (skb->data != skb->payload) {
			free(skb->data);
			free(skb);
		} else
			record_release(skb);
	}
}

/* Frames that arrived but were never released. */
static int
missing(const bool *arrived, int count)
{
	int i, lost = 0;

	for (i = 0; i < count; i++) {
		if (arrived[i] && sReleasedAt[i] < 0)
			lost++;
	}
	return lost;
}

#define TIMEOUT_BOUND	103	/* 100 ms timeout + 1 for "after" + slack */


static void
test_in_order(void)
{
	int i;

	reset();
	start_session(0);
	for (i = 0; i < 100; i++) {
		receive(i);
		advance(1);
	}
	stop_session();
	report("in_order", sReleasedCount == 100 && sOrderErrors == 0
	    && sMaxHold == 0, "%d of 100 released, %d out of order, longest "
	    "wait %ld ms (want 100, 0, 0)", sReleasedCount, sOrderErrors,
	    sMaxHold);
}

static void
test_swapped(void)
{
	int i;

	reset();
	start_session(0);
	for (i = 0; i < 100; i += 2) {
		receive(i + 1);
		advance(2);
		receive(i);
		advance(2);
	}
	stop_session();
	report("swapped", sReleasedCount == 100 && sOrderErrors == 0
	    && sMaxHold <= 2, "%d of 100 released, %d out of order, longest "
	    "wait %ld ms (want 100, 0, at most 2)", sReleasedCount, sOrderErrors,
	    sMaxHold);
}

static void
test_timeout_busy(void)
{
	bool arrived[MAX_FRAMES] = { false };
	int i;

	/* One frame every 7 ms (slow enough that the 64-frame window does not
	 * fill within the timeout), sequence 10 lost. */
	reset();
	start_session(0);
	for (i = 0; i < 60; i++) {
		if (i != 10) {
			receive(i);
			arrived[i] = true;
		}
		advance(7);
	}
	advance(400);
	stop_session();
	report("timeout_busy", missing(arrived, 60) == 0 && sOrderErrors == 0
	    && sMaxHold <= TIMEOUT_BOUND, "%d frames released, %d never, %d out "
	    "of order, longest wait %ld ms (want 59, 0, 0, at most %d)",
	    sReleasedCount, missing(arrived, 60), sOrderErrors, sMaxHold,
	    TIMEOUT_BOUND);
}

static int sRaceArmed;

static void
race_hook(void)
{
	if (!sRaceArmed)
		return;
	sRaceArmed = 0;
	sUnlockHook = NULL;
	receive(40);	/* out of order, arms the work for a whole timeout */
}

static void
test_timeout_race(void)
{
	bool arrived[MAX_FRAMES] = { false };
	int i;

	reset();
	start_session(0);
	for (i = 0; i < 60; i++) {
		if (i != 10) {
			receive(i);
			arrived[i] = true;
		}
		if (i == 11) {
			/* the next run of the work gets the RX path in its way */
			sRaceArmed = 1;
			sUnlockHook = race_hook;
		}
		advance(7);
	}
	advance(400);
	sUnlockHook = NULL;
	stop_session();
	report("timeout_race", missing(arrived, 60) == 0 && sOrderErrors == 0
	    && sMaxHold <= TIMEOUT_BOUND && !sRaceArmed, "%d frames released, "
	    "%d never, longest wait %ld ms (want 0 never, at most %d), race %s",
	    sReleasedCount, missing(arrived, 60), sMaxHold, TIMEOUT_BOUND,
	    sRaceArmed ? "not reached" : "reached");
}

static void
test_timeout_idle(void)
{
	bool arrived[MAX_FRAMES] = { false };
	int i;

	reset();
	start_session(0);
	for (i = 0; i < 9; i++) {
		if (i != 5) {
			receive(i);
			arrived[i] = true;
		}
		advance(1);
	}
	advance(300);
	stop_session();
	report("timeout_idle", missing(arrived, 9) == 0 && sOrderErrors == 0
	    && sMaxHold <= TIMEOUT_BOUND, "%d frames released, %d never, "
	    "longest wait %ld ms (want 8, 0, at most %d)", sReleasedCount,
	    missing(arrived, 9), sMaxHold, TIMEOUT_BOUND);
}

static void
test_bar(void)
{
	bool arrived[MAX_FRAMES] = { false };
	unsigned before = sEvents[RENGA_REORDER_BAR];
	int i;

	reset();
	start_session(0);
	for (i = 0; i < 10; i++) {
		if (i != 5) {
			receive(i);
			arrived[i] = true;
		}
		advance(1);
	}
	advance(5);
	receive_bar(8);		/* the sender gave up on 5 to 7 */
	advance(1);
	stop_session();
	report("bar", missing(arrived, 10) == 0 && sOrderErrors == 0
	    && sMaxHold <= 10 && sEvents[RENGA_REORDER_BAR] - before == 4,
	    "%d frames released, %d never, longest wait %ld ms, %u released by "
	    "the request (want 9, 0, at most 10, 4)", sReleasedCount,
	    missing(arrived, 10), sMaxHold, sEvents[RENGA_REORDER_BAR] - before);
}

static void
test_window(void)
{
	bool arrived[MAX_FRAMES] = { false };
	int i;

	reset();
	start_session(0);
	for (i = 0; i < 200; i++) {
		if (i != 3) {
			receive(i);
			arrived[i] = true;
		}
		advance(1);
	}
	advance(300);
	stop_session();
	report("window", missing(arrived, 200) == 0 && sOrderErrors == 0
	    && sMaxHold <= 70, "%d frames released, %d never, longest wait "
	    "%ld ms (want 199, 0, at most 70: the window of 64 moves before "
	    "the timeout)", sReleasedCount, missing(arrived, 200), sMaxHold);
}

static void
test_drops(void)
{
	int i;

	reset();
	start_session(0);
	for (i = 0; i < 5; i++) {
		receive(i);
		advance(1);
	}
	receive(2);		/* retransmission of a delivered frame */
	receive(7);		/* waits for 5 and 6 */
	receive(7);		/* second copy */
	receive(5);
	receive(6);
	advance(1);
	stop_session();
	report("drops", sReleasedCount == 8 && sDuplicates == 0 && sDropped == 2
	    && sOrderErrors == 0, "%d released, %d delivered twice, %d dropped, "
	    "%d out of order (want 8, 0, 2, 0)", sReleasedCount, sDuplicates,
	    sDropped, sOrderErrors);
}

static void
test_lossy(void)
{
	static bool arrived[MAX_FRAMES];
	const int count = 3000;
	int order[MAX_FRAMES];
	int i, lostSent = 0;

	/* deterministic: a fixed linear congruential generator */
	unsigned int seed = 12345;
#define NEXT_RANDOM()	(seed = seed * 1103515245u + 12345u, (seed >> 16) % 1000)

	memset(arrived, 0, sizeof(arrived));
	for (i = 0; i < count; i++)
		order[i] = i;
	for (i = 0; i + 1 < count; i++) {
		if (NEXT_RANDOM() < 100) {	/* 10 %: swap with the next */
			int t = order[i];
			order[i] = order[i + 1];
			order[i + 1] = t;
			i++;
		}
	}

	/* Sequence numbers wrap at 4096; start near the end to cover it. */
	reset();
	start_session(4096 - 1500);
	for (i = 0; i < count; i++) {
		int frame = order[i];

		if (NEXT_RANDOM() < 20) {	/* 2 % lost */
			lostSent++;
		} else {
			arrived[frame] = true;
			receive_frame((u16)((4096 - 1500 + frame) & IEEE80211_SN_MASK),
			    frame);
		}
		advance(NEXT_RANDOM() < 500 ? 1 : 3);
	}
	advance(400);
	stop_session();
	report("lossy", missing(arrived, count) == 0 && sDuplicates == 0
	    && sOrderErrors == 0 && sMaxHold <= TIMEOUT_BOUND, "%d frames, %d "
	    "lost on the way, %d released, %d never, %d twice, %d out of order, "
	    "longest wait %ld ms (want 0 never, 0, 0, at most %d)", count,
	    lostSent, sReleasedCount, missing(arrived, count), sDuplicates,
	    sOrderErrors, sMaxHold, TIMEOUT_BOUND);
}

static void
test_counters(void)
{
	unsigned released = sEvents[RENGA_REORDER_IN_ORDER]
	    + sEvents[RENGA_REORDER_TIMEOUT] + sEvents[RENGA_REORDER_WINDOW]
	    + sEvents[RENGA_REORDER_BAR];

	/* Over all tests so far: every buffered frame left the buffer one way
	 * (or was flushed when a session stopped, which these tests avoid by
	 * waiting), timeouts and window moves happened, and the lost sequence
	 * numbers were counted. */
	report("counters", sEvents[RENGA_REORDER_BUFFERED] > 0
	    && released == sEvents[RENGA_REORDER_BUFFERED]
	    && sEvents[RENGA_REORDER_TIMEOUT] > 0
	    && sEvents[RENGA_REORDER_WINDOW] > 0
	    && sEvents[RENGA_REORDER_LOST] > 0
	    && sEvents[RENGA_REORDER_DROP_OLD] > 0
	    && sEvents[RENGA_REORDER_DROP_DUP] > 0,
	    "buffered %u, released %u (in order %u, timeout %u, window %u, "
	    "request %u), lost %u, old %u, duplicate %u, %lu ms waited",
	    sEvents[RENGA_REORDER_BUFFERED], released,
	    sEvents[RENGA_REORDER_IN_ORDER], sEvents[RENGA_REORDER_TIMEOUT],
	    sEvents[RENGA_REORDER_WINDOW], sEvents[RENGA_REORDER_BAR],
	    sEvents[RENGA_REORDER_LOST], sEvents[RENGA_REORDER_DROP_OLD],
	    sEvents[RENGA_REORDER_DROP_DUP], sHeldMs);
}


int
main(void)
{
	jiffies = 0xfffff000UL;	/* wraps a 32-bit jiffies during the run */

	test_in_order();
	test_swapped();
	test_timeout_busy();
	test_timeout_race();
	test_timeout_idle();
	test_bar();
	test_window();
	test_drops();
	test_lossy();
	test_counters();
	return sFailures == 0 ? 0 : 1;
}
