/* PipeWire */
/* SPDX-FileCopyrightText: Copyright © 2020 Wim Taymans */
/* SPDX-FileCopyrightText: Copyright © 2021 Sanchayan Maity <sanchayan@asymptotic.io> */
/* SPDX-License-Identifier: MIT */

/*
 * Renga: adapted for pulse_server (src/servers/pulse) from PipeWire's
 * src/modules/module-protocol-pulse/volume.h at commit
 * 9badfb1aab321279029797b7881e4cb4e87e8493 (MIT, see
 * docs/THIRD-PARTY-IMPORTS.md). Changes: struct volume and its helpers
 * only (volume_info and the SPA parameter parser are left out).
 */

#ifndef PULSE_SERVER_VOLUME_H
#define PULSE_SERVER_VOLUME_H

#include <stdbool.h>
#include <stdint.h>

#include "format.h"

struct volume {
	uint8_t channels;
	float values[CHANNELS_MAX];	/* linear */
};

static inline bool volume_valid(const struct volume *vol)
{
	if (vol->channels == 0 || vol->channels > CHANNELS_MAX)
		return false;
	return true;
}

static inline void volume_make(struct volume *vol, uint8_t channels)
{
	uint8_t i;
	for (i = 0; i < channels; i++)
		vol->values[i] = 1.0f;
	vol->channels = channels;
}

#endif
