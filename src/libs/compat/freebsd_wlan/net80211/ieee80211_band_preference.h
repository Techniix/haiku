/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _NET80211_IEEE80211_BAND_PREFERENCE_H_
#define _NET80211_IEEE80211_BAND_PREFERENCE_H_

/*
 * Renga: which access point of a network to join when several send the same
 * name (a mesh, or a router with 2.4 and 5 GHz radios).
 *
 * wpa_supplicant chooses the access point and asks net80211 to associate
 * with it (IEEE80211_MLME_ASSOC). It prefers 5 GHz only when the signals
 * are within about 5 dB of each other, so in a mesh, where the 2.4 GHz
 * radio of the nearest node is often 10 dB or more stronger, it joins
 * 2.4 GHz and the link runs at a fraction of its speed. Renga's rule: an
 * access point of the same network on a higher band (6 GHz above 5 GHz
 * above 2.4 GHz) wins when its signal is at least the threshold (default
 * -70 dBm, where 5 GHz still carries more than 2.4 GHz at full strength);
 * among several such, the highest band, then the strongest signal. Below
 * the threshold wpa_supplicant's choice stands, so a weak 5 GHz signal
 * never beats a strong 2.4 GHz one. Never a lower band than the choice.
 *
 * The setting (on/off and the threshold) is in the Network preferences;
 * net_server passes it to the driver when the driver attaches and before
 * each join through IEEE80211_IOC_HAIKU_BAND_PREFERENCE (i_val: the
 * threshold in dBm, 0 for off), and pins a join of one chosen access point
 * with IEEE80211_IOC_HAIKU_BAND_PIN instead of changing the setting.
 * Pure C without dependencies, so the harness's wifi test uses the same
 * code (wifi.band_*), including the candidate filter and the history
 * below.
 */

#define IEEE80211_BAND_PREFERENCE_DEFAULT	(-70)	/* dBm */
#define IEEE80211_BAND_PREFERENCE_OFF		0
#define IEEE80211_BAND_PREFERENCE_MIN		(-95)	/* lowest threshold */

struct ieee80211_band_candidate {
	unsigned int	freq;		/* MHz */
	int		signal_dbm;
};

/* 3: 6 GHz, 2: 5 GHz, 1: 2.4 GHz and anything else */
static __inline int
ieee80211_band_rank(unsigned int freq)
{
	if (freq >= 5925 && freq <= 7125)
		return 3;
	if (freq >= 4900 && freq < 5925)
		return 2;
	return 1;
}

/*
 * The index of the access point to join, given the candidates (access
 * points of one network, same security) and the one wpa_supplicant chose.
 * threshold_dbm is the setting: IEEE80211_BAND_PREFERENCE_OFF (0) keeps the
 * choice.
 */
static __inline int
ieee80211_band_prefer(const struct ieee80211_band_candidate *candidates,
    int count, int chosen, int threshold_dbm)
{
	int best, i, rank, best_rank;

	if (threshold_dbm >= 0 || chosen < 0 || chosen >= count)
		return chosen;

	best = chosen;
	best_rank = ieee80211_band_rank(candidates[chosen].freq);
	for (i = 0; i < count; i++) {
		if (i == chosen || candidates[i].signal_dbm < threshold_dbm)
			continue;
		rank = ieee80211_band_rank(candidates[i].freq);
		if (rank < best_rank)
			continue;
		if (rank == best_rank && (best == chosen
		    || candidates[i].signal_dbm <= candidates[best].signal_dbm))
			continue;
		best = i;
		best_rank = rank;
	}
	return best;
}

/*
 * The candidates: the access points of the network wpa_supplicant asked
 * for. Same SSID, the same privacy bit and byte-identical RSN and WPA
 * elements (so the association elements wpa_supplicant built, and the
 * AP's RSN element it compares in the 4-way handshake, fit the one joined
 * instead). The chosen access point is added first, so it always has a
 * slot; at most IEEE80211_BAND_MAX_CANDIDATES in all.
 */
#define IEEE80211_BAND_MAX_CANDIDATES	16

struct ieee80211_band_network {
	const unsigned char	*ssid;		/* ssid_len bytes */
	int			ssid_len;
	int			privacy;	/* capinfo privacy bit set */
	const unsigned char	*rsn_ie;	/* whole element, or NULL */
	const unsigned char	*wpa_ie;
};

struct ieee80211_band_list {
	int				count;
	unsigned char			mac[IEEE80211_BAND_MAX_CANDIDATES][6];
	struct ieee80211_band_candidate	candidate[IEEE80211_BAND_MAX_CANDIDATES];
};

static __inline int
ieee80211_band_same_ie(const unsigned char *a, const unsigned char *b)
{
	int i;

	if (a == 0 || b == 0)
		return a == b;
	if (a[1] != b[1])
		return 0;
	for (i = 0; i < 2 + a[1]; i++) {
		if (a[i] != b[i])
			return 0;
	}
	return 1;
}

static __inline int
ieee80211_band_same_network(const struct ieee80211_band_network *a,
    const struct ieee80211_band_network *b)
{
	int i;

	if (a->ssid_len != b->ssid_len || a->ssid_len == 0)
		return 0;
	for (i = 0; i < a->ssid_len; i++) {
		if (a->ssid[i] != b->ssid[i])
			return 0;
	}
	return (a->privacy != 0) == (b->privacy != 0)
	    && ieee80211_band_same_ie(a->rsn_ie, b->rsn_ie)
	    && ieee80211_band_same_ie(a->wpa_ie, b->wpa_ie);
}

static __inline int
ieee80211_band_same_mac(const unsigned char *a, const unsigned char *b)
{
	int i;

	for (i = 0; i < 6; i++) {
		if (a[i] != b[i])
			return 0;
	}
	return 1;
}

/* Adds an access point; 1 if added, 0 if the list is full, it is there
 * already or it is another network. */
static __inline int
ieee80211_band_add(struct ieee80211_band_list *list,
    const struct ieee80211_band_network *wanted,
    const struct ieee80211_band_network *network, const unsigned char *mac,
    unsigned int freq, int signal_dbm)
{
	int i, j;

	if (list->count >= IEEE80211_BAND_MAX_CANDIDATES
	    || !ieee80211_band_same_network(wanted, network))
		return 0;
	for (i = 0; i < list->count; i++) {
		if (ieee80211_band_same_mac(list->mac[i], mac))
			return 0;
	}
	for (j = 0; j < 6; j++)
		list->mac[list->count][j] = mac[j];
	list->candidate[list->count].freq = freq;
	list->candidate[list->count].signal_dbm = signal_dbm;
	list->count++;
	return 1;
}

/*
 * What happened to earlier steering, so it is not repeated when it does
 * not work. Times are milliseconds of a wrapping clock (net80211 ticks).
 *  - A steered join that did not complete (authentication or association
 *    failed or timed out: wpa_supplicant asks again before the link came
 *    up on the target) puts the target on a list for
 *    IEEE80211_BAND_FAILED_MS; it is not steered to meanwhile.
 *  - No steering while a join is pinned to the access point asked for
 *    (a join of one chosen access point, for IEEE80211_BAND_PIN_MS or
 *    until a link comes up).
 *  - No steering to the access point the link is already on: when
 *    wpa_supplicant roams from it to a stronger 2.4 GHz one, that roam
 *    stands instead of being sent straight back.
 */
#define IEEE80211_BAND_FAILED_MS	60000
#define IEEE80211_BAND_PIN_MS		30000
#define IEEE80211_BAND_FAILED_SLOTS	4

struct ieee80211_band_history {
	int		steered;		/* a steered join is under way */
	unsigned char	target[6];
	int		pinned;
	int		pinned_until;
	struct {
		unsigned char	mac[6];
		int		until;
		int		used;
	} failed[IEEE80211_BAND_FAILED_SLOTS];
};

static __inline int
ieee80211_band_before(int now, int until)
{
	return (int)((unsigned int)until - (unsigned int)now) > 0;
}

static __inline void
ieee80211_band_note_failed(struct ieee80211_band_history *h,
    const unsigned char *mac, int now)
{
	int i, j, slot = -1;

	/* the same access point again, else a free or expired slot, else the
	 * one that ends first */
	for (i = 0; i < IEEE80211_BAND_FAILED_SLOTS && slot < 0; i++) {
		if (h->failed[i].used
		    && ieee80211_band_same_mac(h->failed[i].mac, mac))
			slot = i;
	}
	for (i = 0; i < IEEE80211_BAND_FAILED_SLOTS && slot < 0; i++) {
		if (!h->failed[i].used
		    || !ieee80211_band_before(now, h->failed[i].until))
			slot = i;
	}
	if (slot < 0) {
		slot = 0;
		for (i = 1; i < IEEE80211_BAND_FAILED_SLOTS; i++) {
			if ((int)((unsigned int)h->failed[i].until
			    - (unsigned int)h->failed[slot].until) < 0)
				slot = i;
		}
	}
	for (j = 0; j < 6; j++)
		h->failed[slot].mac[j] = mac[j];
	h->failed[slot].until = now + IEEE80211_BAND_FAILED_MS;
	h->failed[slot].used = 1;
}

static __inline int
ieee80211_band_failed(const struct ieee80211_band_history *h,
    const unsigned char *mac, int now)
{
	int i;

	for (i = 0; i < IEEE80211_BAND_FAILED_SLOTS; i++) {
		if (h->failed[i].used && ieee80211_band_before(now,
		    h->failed[i].until)
		    && ieee80211_band_same_mac(h->failed[i].mac, mac))
			return 1;
	}
	return 0;
}

/* A link came up on mac (the steered target or anything else). */
static __inline void
ieee80211_band_note_joined(struct ieee80211_band_history *h,
    const unsigned char *mac)
{
	(void)mac;
	h->steered = 0;
	h->pinned = 0;
}

/* The next join is for the access point asked for, no steering. */
static __inline void
ieee80211_band_pin(struct ieee80211_band_history *h, int now)
{
	h->pinned = 1;
	h->pinned_until = now + IEEE80211_BAND_PIN_MS;
}

/*
 * The decision for one association request: the index in list to join
 * (chosen, the one wpa_supplicant asked for, unless steering applies).
 * current: the BSSID the link is on now, or NULL. Records a steering in h.
 */
static __inline int
ieee80211_band_decide(struct ieee80211_band_history *h,
    const struct ieee80211_band_list *list, int chosen, int threshold_dbm,
    const unsigned char *current, int now)
{
	struct ieee80211_band_candidate usable[IEEE80211_BAND_MAX_CANDIDATES];
	int i, best;

	/* The steered join before this one did not come up: give up on it. */
	if (h->steered) {
		ieee80211_band_note_failed(h, h->target, now);
		h->steered = 0;
	}
	if (h->pinned && !ieee80211_band_before(now, h->pinned_until))
		h->pinned = 0;
	if (h->pinned || chosen < 0 || chosen >= list->count)
		return chosen;

	for (i = 0; i < list->count; i++) {
		usable[i] = list->candidate[i];
		if (i != chosen && ieee80211_band_failed(h, list->mac[i], now))
			usable[i].signal_dbm = -1000;	/* never at the threshold */
	}
	best = ieee80211_band_prefer(usable, list->count, chosen, threshold_dbm);
	if (best == chosen)
		return chosen;
	if (current != 0 && ieee80211_band_same_mac(list->mac[best], current))
		return chosen;	/* a roam away from it: let it stand */

	h->steered = 1;
	for (i = 0; i < 6; i++)
		h->target[i] = list->mac[best][i];
	return best;
}

#endif /* _NET80211_IEEE80211_BAND_PREFERENCE_H_ */
