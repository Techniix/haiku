/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _LKPI_KEY_FALLBACK_H_
#define _LKPI_KEY_FALLBACK_H_

/*
 * Renga: moving a key the card did not take to software (LinuxKPI 802.11
 * lkpi_iv_key_software()).
 *
 * Setting the software flags is not enough. With hw_crypto on, the cipher
 * is in ic_cryptocaps, so ieee80211_crypto_newkey() left the key's
 * software flags clear, and net80211 called the cipher's setkey (for CCMP,
 * ccmp_setkey(), which builds the AES key schedule only when
 * IEEE80211_KEY_SWENCRYPT is set) before the driver's set_key. After the
 * flags change, setkey has to run again, or net80211 encrypts with an
 * empty schedule and the link is dead.
 *
 * Header-only C without includes (the caller provides uint32_t), with the
 * net80211 flag values and the cipher's setkey passed in, so the
 * harness's wifi test runs the same code (wifi.key_fallback).
 * Returns the cipher's setkey result: nonzero when the key is usable.
 */
static inline int
lkpi_key_to_software(uint32_t *wk_flags, uint32_t swcrypt_flags,
    uint32_t swmic_flags, int with_mic, int (*setkey)(void *key), void *key)
{
	*wk_flags |= swcrypt_flags;
	if (with_mic)
		*wk_flags |= swmic_flags;
	return (setkey(key));
}

#endif /* _LKPI_KEY_FALLBACK_H_ */
