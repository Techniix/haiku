/* PipeWire */
/* SPDX-FileCopyrightText: Copyright © 2020 Wim Taymans */
/* SPDX-License-Identifier: MIT */

/*
 * Renga: adapted for pulse_server (src/servers/pulse) from PipeWire's
 * src/modules/module-protocol-pulse/format.h at commit
 * 9badfb1aab321279029797b7881e4cb4e87e8493 (MIT, see
 * docs/THIRD-PARTY-IMPORTS.md). Changes: no SPA types. Sample formats and
 * channel positions stay in the Pulse protocol's own numbering (PipeWire
 * converts them to SPA ids), so the *_pa2id and *_id2pa conversions are
 * gone; the SPA pod builders and parsers are left out; struct format_info
 * keeps its properties in struct props (props.h). CHANNELS_MAX is the
 * protocol's 32 (PA_CHANNELS_MAX).
 */

#ifndef PULSE_SERVER_FORMAT_H
#define PULSE_SERVER_FORMAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "props.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RATE_MAX	(48000u*32u)
#define CHANNELS_MAX	(32u)

enum sample_format {
	SAMPLE_U8,
	SAMPLE_ALAW,
	SAMPLE_ULAW,
	SAMPLE_S16LE,
	SAMPLE_S16BE,
	SAMPLE_FLOAT32LE,
	SAMPLE_FLOAT32BE,
	SAMPLE_S32LE,
	SAMPLE_S32BE,
	SAMPLE_S24LE,
	SAMPLE_S24BE,
	SAMPLE_S24_32LE,
	SAMPLE_S24_32BE,
	SAMPLE_MAX,
	SAMPLE_INVALID = -1
};

struct format {
	uint32_t pa;
	const char *name;
	uint32_t size;
};

struct sample_spec {
	uint32_t format;	/* enum sample_format */
	uint32_t rate;
	uint8_t channels;
};

enum channel_position {
	CHANNEL_POSITION_INVALID = -1,
	CHANNEL_POSITION_MONO = 0,
	CHANNEL_POSITION_FRONT_LEFT,
	CHANNEL_POSITION_FRONT_RIGHT,
	CHANNEL_POSITION_FRONT_CENTER,

	CHANNEL_POSITION_REAR_CENTER,
	CHANNEL_POSITION_REAR_LEFT,
	CHANNEL_POSITION_REAR_RIGHT,

	CHANNEL_POSITION_LFE,
	CHANNEL_POSITION_FRONT_LEFT_OF_CENTER,
	CHANNEL_POSITION_FRONT_RIGHT_OF_CENTER,

	CHANNEL_POSITION_SIDE_LEFT,
	CHANNEL_POSITION_SIDE_RIGHT,
	CHANNEL_POSITION_AUX0,
	CHANNEL_POSITION_AUX31 = CHANNEL_POSITION_AUX0 + 31,

	CHANNEL_POSITION_TOP_CENTER,

	CHANNEL_POSITION_TOP_FRONT_LEFT,
	CHANNEL_POSITION_TOP_FRONT_RIGHT,
	CHANNEL_POSITION_TOP_FRONT_CENTER,

	CHANNEL_POSITION_TOP_REAR_LEFT,
	CHANNEL_POSITION_TOP_REAR_RIGHT,
	CHANNEL_POSITION_TOP_REAR_CENTER,

	CHANNEL_POSITION_MAX
};

struct channel_map {
	uint8_t channels;
	uint32_t map[CHANNELS_MAX];	/* enum channel_position */
};

enum encoding {
	ENCODING_ANY,
	ENCODING_PCM,
	ENCODING_AC3_IEC61937,
	ENCODING_EAC3_IEC61937,
	ENCODING_MPEG_IEC61937,
	ENCODING_DTS_IEC61937,
	ENCODING_MPEG2_AAC_IEC61937,
	ENCODING_TRUEHD_IEC61937,
	ENCODING_DTSHD_IEC61937,
	ENCODING_MAX,
	ENCODING_INVALID = -1,
};

struct format_info {
	enum encoding encoding;
	struct props *props;
};

const char *format_name(uint32_t format);
uint32_t format_paname2pa(const char *name, size_t size);

uint32_t sample_spec_frame_size(const struct sample_spec *ss);
uint32_t sample_spec_sample_size(const struct sample_spec *ss);
void sample_spec_silence(const struct sample_spec *ss, void *data, size_t size);
bool sample_spec_valid(const struct sample_spec *ss);

const char *channel_paname(uint32_t channel);
uint32_t channel_paname2pa(const char *name, size_t size);

void channel_map_parse(const char *str, struct channel_map *map);
bool channel_map_valid(const struct channel_map *map);
/* the default map for that many channels (PA_CHANNEL_MAP_DEFAULT) */
void channel_map_default(struct channel_map *map, uint8_t channels);

int format_info_from_spec(struct format_info *info, const struct sample_spec *ss,
			  const struct channel_map *map);
int format_info_to_spec(const struct format_info *info, struct sample_spec *ss,
		struct channel_map *map);
void format_info_clear(struct format_info *info);

#ifdef __cplusplus
}
#endif

#endif
