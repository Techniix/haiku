/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _LKPI_WIFI_COUNTERS_H_
#define _LKPI_WIFI_COUNTERS_H_

/*
 * Renga: the station's traffic counters for "lkpictl wifi-stats", kept by
 * LinuxKPI 802.11 itself (linux_80211.c).
 *
 * In Linux, mac80211 counts a station's packets, bytes and signal and keeps
 * its last receive rate (sta_set_sinfo()); a driver's sta_statistics only
 * adds what the firmware knows. LinuxKPI asked the driver alone, and mt7921
 * fills only the transmit rate, failures and retries, so wifi-stats showed
 * 0 packets and a signal of 0 dBm. And the receive rate was copied from
 * every frame of the access point, beacons included, which go at the
 * lowest basic rate: "legacy 1000 kbit/s" on 2.4 GHz however fast the link.
 * The transmit rate came from the driver's last transmit status, and
 * LinuxKPI asks for a status for every frame, management frames at the
 * basic rate too.
 *
 * As mac80211 does: packets and bytes of data frames in each direction,
 * the signal of every frame from the access point (last and a running
 * average), the receive rate of unicast data frames only, and from the
 * transmit status the acknowledged and failed data frames, their retries
 * and the rate of the last acknowledged one.
 *
 * Header-only C, no includes (the includer provides uint8_t, uint16_t,
 * uint32_t, uint64_t, int32_t and bool), so the harness's wifi test runs
 * the same code (wifi.counters_*).
 */

struct lkpi_wifi_counters {
	uint64_t	rx_packets;
	uint64_t	rx_bytes;
	uint64_t	tx_packets;
	uint64_t	tx_bytes;
	uint64_t	tx_acked;
	uint64_t	tx_failed;
	uint64_t	tx_retries;
	int32_t		signal_avg16;	/* dBm * 16, average over 1/8 */
	int32_t		last_signal;	/* dBm */
	bool		have_signal;
};

/* frame_control of an 802.11 header (little endian on the air) */
static inline uint16_t
lkpi_wc_fc(const uint8_t *hdr)
{
	return (uint16_t)(hdr[0] | (hdr[1] << 8));
}

/* A data frame that carries data (not a null function frame). */
static inline bool
lkpi_wc_is_data(const uint8_t *hdr, uint32_t len)
{
	uint16_t fc;

	if (len < 24)
		return (false);
	fc = lkpi_wc_fc(hdr);
	return ((fc & 0x000c) == 0x0008 && (fc & 0x0040) == 0);
}

/* addr1, the receiver: group addressed? */
static inline bool
lkpi_wc_is_group(const uint8_t *hdr)
{
	return ((hdr[4] & 0x01) != 0);
}

/* Frames whose rate is the link's rate: unicast data (mac80211's
 * last_rate). Beacons and other management frames use a basic rate. */
static inline bool
lkpi_wc_rate_frame(const uint8_t *hdr, uint32_t len)
{
	return (lkpi_wc_is_data(hdr, len) && !lkpi_wc_is_group(hdr));
}

/* A frame received from the station; signal in dBm if valid. */
static inline void
lkpi_wc_rx(struct lkpi_wifi_counters *c, const uint8_t *hdr, uint32_t len,
    bool signal_valid, int signal_dbm)
{
	if (signal_valid && signal_dbm < 0 && signal_dbm > -128) {
		c->last_signal = signal_dbm;
		if (!c->have_signal)
			c->signal_avg16 = signal_dbm * 16;
		else
			c->signal_avg16 += (signal_dbm * 16 - c->signal_avg16) / 8;
		c->have_signal = true;
	}
	if (lkpi_wc_is_data(hdr, len)) {
		c->rx_packets++;
		c->rx_bytes += len;
	}
}

/* A frame handed to the driver for the station. */
static inline void
lkpi_wc_tx(struct lkpi_wifi_counters *c, const uint8_t *hdr, uint32_t len)
{
	if (lkpi_wc_is_data(hdr, len)) {
		c->tx_packets++;
		c->tx_bytes += len;
	}
}

/* The transmit status of a frame: acknowledged or not, and the number of
 * attempts (1 + retries; 0 when the driver does not say). Returns whether
 * the frame's rate is the link's rate (an acknowledged unicast data frame). */
static inline bool
lkpi_wc_tx_status(struct lkpi_wifi_counters *c, const uint8_t *hdr,
    uint32_t len, bool acked, int attempts)
{
	if (!lkpi_wc_rate_frame(hdr, len))
		return (false);
	if (acked)
		c->tx_acked++;
	else
		c->tx_failed++;
	if (attempts > 1)
		c->tx_retries += attempts - 1;
	return (acked);
}

/* The signal to report: the average, rounded, in dBm (0: none yet). */
static inline int
lkpi_wc_signal(const struct lkpi_wifi_counters *c)
{
	if (!c->have_signal)
		return (0);
	return ((c->signal_avg16 - 8) / 16);
}

/*
 * Whether a received frame goes to the station at all. A driver marks
 * RX_FLAG_ONLY_MONITOR (mac80211.h, BIT(25)) on frames that are for monitor
 * interfaces only; mt76 does so for frames the card decrypted that failed
 * its replay or integrity checks (mt76_check_ccmp_pn()). mac80211 never
 * hands them to a station, and with the IV stripped net80211 cannot check
 * them itself, so LinuxKPI drops them (wlan.crypto.rx_dropped_by_card).
 */
#define LKPI_WC_RX_FLAG_ONLY_MONITOR	(1U << 25)

static inline bool
lkpi_wc_rx_for_station(uint32_t rx_status_flags)
{
	return ((rx_status_flags & LKPI_WC_RX_FLAG_ONLY_MONITOR) == 0);
}

#endif /* _LKPI_WIFI_COUNTERS_H_ */
