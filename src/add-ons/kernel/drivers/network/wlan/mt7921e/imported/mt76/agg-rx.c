// SPDX-License-Identifier: BSD-3-Clause-Clear
/*
 * Copyright (C) 2018 Felix Fietkau <nbd@nbd.name>
 */
#include "mt76.h"

/*
 * Renga: receive-reordering counters for "lkpictl wifi-stats" (LinuxKPI
 * lkpi_control.c, keys wlan.reorder.*): why frames left the reorder buffer,
 * how many sequence numbers were given up as lost and how long buffered
 * frames waited. The unit test (3rdparty/ce/tests/linuxkpi/
 * wlan_reorder_test.c) defines RENGA_REORDER itself.
 */
#define RENGA_REORDER_BUFFERED	0	/* stored out of order */
#define RENGA_REORDER_IN_ORDER	1	/* released once the gap filled */
#define RENGA_REORDER_TIMEOUT	2	/* released by the reorder timeout */
#define RENGA_REORDER_WINDOW	3	/* pushed out by a window move */
#define RENGA_REORDER_BAR	4	/* released by a block-ack request */
#define RENGA_REORDER_LOST	5	/* sequence number given up, no frame */
#define RENGA_REORDER_DROP_OLD	6	/* behind the window (duplicate) */
#define RENGA_REORDER_DROP_DUP	7	/* slot already taken */
#ifndef RENGA_REORDER
#ifdef __HAIKU__
void lkpi_perf_reorder(int event, unsigned int held_ms);
#define RENGA_REORDER(event, held_ms)	lkpi_perf_reorder(event, held_ms)
#else
#define RENGA_REORDER(event, held_ms)	do { } while (0)
#endif
#endif

static unsigned long mt76_aggr_tid_to_timeo(u8 tidno)
{
	/* Currently voice traffic (AC_VO) always runs without aggregation,
	 * no special handling is needed. AC_BE/AC_BK use tids 0-3. Just check
	 * for non AC_BK/AC_BE and set smaller timeout for it. */
	return HZ / (tidno >= 4 ? 25 : 10);
}

static void
mt76_aggr_release(struct mt76_rx_tid *tid, struct sk_buff_head *frames, int idx,
		  int reason)
{
	struct sk_buff *skb;

	tid->head = ieee80211_sn_inc(tid->head);

	skb = tid->reorder_buf[idx];
	if (!skb) {
		/* Renga: a sequence number given up without its frame */
		if (reason != RENGA_REORDER_IN_ORDER)
			RENGA_REORDER(RENGA_REORDER_LOST, 0);
		return;
	}

	RENGA_REORDER(reason, (u32)jiffies -
	    ((struct mt76_rx_status *)skb->cb)->reorder_time);
	tid->reorder_buf[idx] = NULL;
	tid->nframes--;
	__skb_queue_tail(frames, skb);
}

static void
mt76_rx_aggr_release_frames(struct mt76_rx_tid *tid,
			    struct sk_buff_head *frames,
			    u16 head, int reason)
{
	int idx;

	while (ieee80211_sn_less(tid->head, head)) {
		idx = tid->head % tid->size;
		mt76_aggr_release(tid, frames, idx, reason);
	}
}

/*
 * Renga: reason is what let these frames go (RENGA_REORDER_IN_ORDER when
 * the gap before them was filled; the timeout, window move or block-ack
 * request that gave the gap up otherwise), for the counters only.
 */
static void
mt76_rx_aggr_release_head(struct mt76_rx_tid *tid, struct sk_buff_head *frames,
			  int reason)
{
	int idx = tid->head % tid->size;

	while (tid->reorder_buf[idx]) {
		mt76_aggr_release(tid, frames, idx, reason);
		idx = tid->head % tid->size;
	}
}

static void
mt76_rx_aggr_check_release(struct mt76_rx_tid *tid, struct sk_buff_head *frames)
{
	struct mt76_rx_status *status;
	struct sk_buff *skb;
	int start, idx, nframes;
	int reason = RENGA_REORDER_IN_ORDER;	/* Renga */

	if (!tid->nframes)
		return;

	mt76_rx_aggr_release_head(tid, frames, RENGA_REORDER_IN_ORDER);

	start = tid->head % tid->size;
	nframes = tid->nframes;

	for (idx = (tid->head + 1) % tid->size;
	     idx != start && nframes;
	     idx = (idx + 1) % tid->size) {
		skb = tid->reorder_buf[idx];
		if (!skb)
			continue;

		nframes--;
		status = (struct mt76_rx_status *)skb->cb;
		if (!time_after32(jiffies,
				  status->reorder_time +
				  mt76_aggr_tid_to_timeo(tid->num)))
			continue;

		mt76_rx_aggr_release_frames(tid, frames, status->seqno,
					    RENGA_REORDER_TIMEOUT);
		reason = RENGA_REORDER_TIMEOUT;
	}

	mt76_rx_aggr_release_head(tid, frames, reason);
}

/*
 * Renga: the delay until the oldest frame still buffered is due, so the
 * reorder work runs when that frame times out. Linux re-arms the work for
 * a whole timeout after each run (and queue_delayed_work() does not move a
 * pending work), so a frame buffered just after the work was queued waited
 * nearly two timeouts (up to ~200 ms for best effort, the maintainer's
 * "264 ms loaded ping"). A frame is due once time_after32(jiffies,
 * reorder_time + timeout), as mt76_rx_aggr_check_release() tests.
 */
static unsigned long
mt76_rx_aggr_next_timeout(struct mt76_rx_tid *tid)
{
	unsigned long timeo = mt76_aggr_tid_to_timeo(tid->num);
	u32 now = jiffies, oldest = 0;
	int idx, nframes = tid->nframes;

	for (idx = 0; idx < tid->size && nframes; idx++) {
		struct sk_buff *skb = tid->reorder_buf[idx];
		u32 age;

		if (!skb)
			continue;
		nframes--;
		age = now - ((struct mt76_rx_status *)skb->cb)->reorder_time;
		if (age > oldest)
			oldest = age;
	}

	if (oldest >= timeo)
		return 1;
	return timeo + 1 - oldest;
}

static void
mt76_rx_aggr_reorder_work(struct work_struct *work)
{
	struct mt76_rx_tid *tid = container_of(work, struct mt76_rx_tid,
					       reorder_work.work);
	struct mt76_dev *dev = tid->dev;
	struct sk_buff_head frames;
	unsigned long next = 0;	/* Renga */
	int nframes;

	__skb_queue_head_init(&frames);

	local_bh_disable();
	rcu_read_lock();

	spin_lock(&tid->lock);
	mt76_rx_aggr_check_release(tid, &frames);
	nframes = tid->nframes;
	if (nframes)
		next = mt76_rx_aggr_next_timeout(tid);	/* Renga */
	spin_unlock(&tid->lock);

#if defined(__HAIKU__)
	/*
	 * Renga: mod, not queue. Between the unlock above and here the RX
	 * path may buffer a frame and arm the work for a whole timeout; a
	 * queue_delayed_work() would then be ignored and the frames due now
	 * would wait for that timeout too. The RX path itself keeps
	 * queue_delayed_work(), so a pending work is not pushed out.
	 * (work_queue: set by the first queueing of the work, LinuxKPI.)
	 */
	if (nframes)
		mod_delayed_work(tid->reorder_work.work.work_queue,
				 &tid->reorder_work, next);
#else
	if (nframes)
		ieee80211_queue_delayed_work(tid->dev->hw, &tid->reorder_work,
					     next);
#endif
	mt76_rx_complete(dev, &frames, NULL);

	rcu_read_unlock();
	local_bh_enable();
}

static void
mt76_rx_aggr_check_ctl(struct sk_buff *skb, struct sk_buff_head *frames)
{
	struct mt76_rx_status *status = (struct mt76_rx_status *)skb->cb;
	struct ieee80211_bar *bar = mt76_skb_get_hdr(skb);
	struct mt76_wcid *wcid = status->wcid;
	struct mt76_rx_tid *tid;
	u8 tidno;
	u16 seqno;

	if (!ieee80211_is_ctl(bar->frame_control))
		return;

	if (!ieee80211_is_back_req(bar->frame_control))
		return;

	status->qos_ctl = tidno = le16_to_cpu(bar->control) >> 12;
	seqno = IEEE80211_SEQ_TO_SN(le16_to_cpu(bar->start_seq_num));
	tid = rcu_dereference(wcid->aggr[tidno]);
	if (!tid)
		return;

	spin_lock_bh(&tid->lock);
	if (!tid->stopped) {
		mt76_rx_aggr_release_frames(tid, frames, seqno,
					    RENGA_REORDER_BAR);
		mt76_rx_aggr_release_head(tid, frames, RENGA_REORDER_BAR);
	}
	spin_unlock_bh(&tid->lock);
}

void mt76_rx_aggr_reorder(struct sk_buff *skb, struct sk_buff_head *frames)
{
	struct mt76_rx_status *status = (struct mt76_rx_status *)skb->cb;
	struct mt76_wcid *wcid = status->wcid;
	struct ieee80211_sta *sta;
	struct mt76_rx_tid *tid;
	bool sn_less;
	u16 seqno, head, size, idx;
	int reason = RENGA_REORDER_IN_ORDER;	/* Renga */
	u8 tidno = status->qos_ctl & IEEE80211_QOS_CTL_TID_MASK;
	u8 ackp;

	__skb_queue_tail(frames, skb);

	sta = wcid_to_sta(wcid);
	if (!sta)
		return;

	if (!status->aggr) {
		if (!(status->flag & RX_FLAG_8023))
			mt76_rx_aggr_check_ctl(skb, frames);
		return;
	}

	/* not part of a BA session */
	ackp = status->qos_ctl & IEEE80211_QOS_CTL_ACK_POLICY_MASK;
	if (ackp == IEEE80211_QOS_CTL_ACK_POLICY_NOACK)
		return;

	if (wcid->def_wcid)
		wcid = wcid->def_wcid;
	tid = rcu_dereference(wcid->aggr[tidno]);
	if (!tid)
		return;

	status->flag |= RX_FLAG_DUP_VALIDATED;
	spin_lock_bh(&tid->lock);

	if (tid->stopped)
		goto out;

	head = tid->head;
	seqno = status->seqno;
	size = tid->size;
	sn_less = ieee80211_sn_less(seqno, head);

	if (!tid->started) {
		if (sn_less)
			goto out;

		tid->started = true;
	}

	if (sn_less) {
		RENGA_REORDER(RENGA_REORDER_DROP_OLD, 0);
		__skb_unlink(skb, frames);
		dev_kfree_skb(skb);
		goto out;
	}

	if (seqno == head) {
		tid->head = ieee80211_sn_inc(head);
		if (tid->nframes)
			mt76_rx_aggr_release_head(tid, frames,
						  RENGA_REORDER_IN_ORDER);
		goto out;
	}

	__skb_unlink(skb, frames);

	/*
	 * Frame sequence number exceeds buffering window, free up some space
	 * by releasing previous frames
	 */
	if (!ieee80211_sn_less(seqno, head + size)) {
		head = ieee80211_sn_inc(ieee80211_sn_sub(seqno, size));
		mt76_rx_aggr_release_frames(tid, frames, head,
					    RENGA_REORDER_WINDOW);
		reason = RENGA_REORDER_WINDOW;
	}

	idx = seqno % size;

	/* Discard if the current slot is already in use */
	if (tid->reorder_buf[idx]) {
		RENGA_REORDER(RENGA_REORDER_DROP_DUP, 0);
		dev_kfree_skb(skb);
		goto out;
	}

	status->reorder_time = jiffies;
	tid->reorder_buf[idx] = skb;
	tid->nframes++;
	RENGA_REORDER(RENGA_REORDER_BUFFERED, 0);
	mt76_rx_aggr_release_head(tid, frames, reason);

	ieee80211_queue_delayed_work(tid->dev->hw, &tid->reorder_work,
				     mt76_aggr_tid_to_timeo(tid->num));

out:
	spin_unlock_bh(&tid->lock);
}

int mt76_rx_aggr_start(struct mt76_dev *dev, struct mt76_wcid *wcid, u8 tidno,
		       u16 ssn, u16 size)
{
	struct mt76_rx_tid *tid;

	mt76_rx_aggr_stop(dev, wcid, tidno);

	tid = kzalloc_flex(*tid, reorder_buf, size);
	if (!tid)
		return -ENOMEM;

	tid->dev = dev;
	tid->head = ssn;
	tid->size = size;
	tid->num = tidno;
	INIT_DELAYED_WORK(&tid->reorder_work, mt76_rx_aggr_reorder_work);
	spin_lock_init(&tid->lock);

	rcu_assign_pointer(wcid->aggr[tidno], tid);

	return 0;
}
EXPORT_SYMBOL_GPL(mt76_rx_aggr_start);

static void mt76_rx_aggr_shutdown(struct mt76_dev *dev, struct mt76_rx_tid *tid)
{
	u16 size = tid->size;
	int i;

	spin_lock_bh(&tid->lock);

	tid->stopped = true;
	for (i = 0; tid->nframes && i < size; i++) {
		struct sk_buff *skb = tid->reorder_buf[i];

		if (!skb)
			continue;

		tid->reorder_buf[i] = NULL;
		tid->nframes--;
		dev_kfree_skb(skb);
	}

	spin_unlock_bh(&tid->lock);

	cancel_delayed_work_sync(&tid->reorder_work);
}

void mt76_rx_aggr_stop(struct mt76_dev *dev, struct mt76_wcid *wcid, u8 tidno)
{
	struct mt76_rx_tid *tid = NULL;

	tid = rcu_replace_pointer(wcid->aggr[tidno], tid,
				  lockdep_is_held(&dev->mutex));
	if (tid) {
		mt76_rx_aggr_shutdown(dev, tid);
		kfree_rcu(tid, rcu_head);
	}
}
EXPORT_SYMBOL_GPL(mt76_rx_aggr_stop);
