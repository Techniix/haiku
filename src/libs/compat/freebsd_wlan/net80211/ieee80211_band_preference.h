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
 * net_server passes it to the driver before each join through
 * IEEE80211_IOC_HAIKU_BAND_PREFERENCE (i_val: the threshold in dBm, 0 for
 * off). Pure C without dependencies, so the harness's wifi test uses the
 * same code (wifi.band_*).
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

#endif /* _NET80211_IEEE80211_BAND_PREFERENCE_H_ */
