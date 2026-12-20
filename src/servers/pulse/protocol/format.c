/* PipeWire */
/* SPDX-FileCopyrightText: Copyright © 2020 Wim Taymans */
/* SPDX-License-Identifier: MIT */

/*
 * Renga: adapted for pulse_server (src/servers/pulse) from PipeWire's
 * src/modules/module-protocol-pulse/format.c at commit
 * 9badfb1aab321279029797b7881e4cb4e87e8493 (MIT, see
 * docs/THIRD-PARTY-IMPORTS.md). Changes: the tables keep the Pulse
 * numbering and names without SPA ids; sample_spec_frame_size() works on
 * Pulse formats; channel_map_parse() keeps PipeWire's named layouts;
 * format_info_to_spec()/format_info_from_spec() read and write the format
 * properties with a small JSON string and integer reader in the place of
 * spa_json; the SPA pod parts are left out; channel_map_default() is
 * Renga's.
 */

#include "format.h"
#include "defs.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define N_ELEMENTS(a)	(sizeof(a) / sizeof((a)[0]))

static const struct format audio_formats[] = {
	[SAMPLE_U8] = { SAMPLE_U8, "u8", 1 },
	[SAMPLE_ALAW] = { SAMPLE_ALAW, "alaw", 1 },
	[SAMPLE_ULAW] = { SAMPLE_ULAW, "ulaw", 1 },
	[SAMPLE_S16LE] = { SAMPLE_S16LE, "s16le", 2 },
	[SAMPLE_S16BE] = { SAMPLE_S16BE, "s16be", 2 },
	[SAMPLE_FLOAT32LE] = { SAMPLE_FLOAT32LE, "float32le", 4 },
	[SAMPLE_FLOAT32BE] = { SAMPLE_FLOAT32BE, "float32be", 4 },
	[SAMPLE_S32LE] = { SAMPLE_S32LE, "s32le", 4 },
	[SAMPLE_S32BE] = { SAMPLE_S32BE, "s32be", 4 },
	[SAMPLE_S24LE] = { SAMPLE_S24LE, "s24le", 3 },
	[SAMPLE_S24BE] = { SAMPLE_S24BE, "s24be", 3 },
	[SAMPLE_S24_32LE] = { SAMPLE_S24_32LE, "s24-32le", 4 },
	[SAMPLE_S24_32BE] = { SAMPLE_S24_32BE, "s24-32be", 4 },

	{ SAMPLE_U8, "8", 1 },
	{ SAMPLE_ULAW, "mulaw", 1 },

	/* Renga: x86 and other little-endian hosts only */
	{ SAMPLE_S16LE, "s16ne", 2 },
	{ SAMPLE_S16LE, "s16", 2 },
	{ SAMPLE_S16LE, "16", 2 },
	{ SAMPLE_FLOAT32LE, "float32ne", 4 },
	{ SAMPLE_FLOAT32LE, "float32", 4 },
	{ SAMPLE_FLOAT32LE, "float", 4 },
	{ SAMPLE_S32LE, "s32ne", 4 },
	{ SAMPLE_S32LE, "s32", 4 },
	{ SAMPLE_S32LE, "32", 4 },
	{ SAMPLE_S24LE, "s24ne", 3 },
	{ SAMPLE_S24LE, "s24", 3 },
	{ SAMPLE_S24LE, "24", 3 },
	{ SAMPLE_S24_32LE, "s24-32ne", 4 },
	{ SAMPLE_S24_32LE, "s24-32", 4 },

	{ SAMPLE_S16BE, "s16re", 2 },
	{ SAMPLE_FLOAT32BE, "float32re", 4 },
	{ SAMPLE_S32BE, "s32re", 4 },
	{ SAMPLE_S24BE, "s24re", 3 },
	{ SAMPLE_S24_32BE, "s24-32re", 4 },
};

static const char * const audio_channels[CHANNEL_POSITION_MAX] = {
	[CHANNEL_POSITION_MONO] = "mono",

	[CHANNEL_POSITION_FRONT_LEFT] = "front-left",
	[CHANNEL_POSITION_FRONT_RIGHT] = "front-right",
	[CHANNEL_POSITION_FRONT_CENTER] = "front-center",

	[CHANNEL_POSITION_REAR_CENTER] = "rear-center",
	[CHANNEL_POSITION_REAR_LEFT] = "rear-left",
	[CHANNEL_POSITION_REAR_RIGHT] = "rear-right",

	[CHANNEL_POSITION_LFE] = "lfe",
	[CHANNEL_POSITION_FRONT_LEFT_OF_CENTER] = "front-left-of-center",
	[CHANNEL_POSITION_FRONT_RIGHT_OF_CENTER] = "front-right-of-center",

	[CHANNEL_POSITION_SIDE_LEFT] = "side-left",
	[CHANNEL_POSITION_SIDE_RIGHT] = "side-right",

	[CHANNEL_POSITION_AUX0 + 0] = "aux0",
	[CHANNEL_POSITION_AUX0 + 1] = "aux1",
	[CHANNEL_POSITION_AUX0 + 2] = "aux2",
	[CHANNEL_POSITION_AUX0 + 3] = "aux3",
	[CHANNEL_POSITION_AUX0 + 4] = "aux4",
	[CHANNEL_POSITION_AUX0 + 5] = "aux5",
	[CHANNEL_POSITION_AUX0 + 6] = "aux6",
	[CHANNEL_POSITION_AUX0 + 7] = "aux7",
	[CHANNEL_POSITION_AUX0 + 8] = "aux8",
	[CHANNEL_POSITION_AUX0 + 9] = "aux9",
	[CHANNEL_POSITION_AUX0 + 10] = "aux10",
	[CHANNEL_POSITION_AUX0 + 11] = "aux11",
	[CHANNEL_POSITION_AUX0 + 12] = "aux12",
	[CHANNEL_POSITION_AUX0 + 13] = "aux13",
	[CHANNEL_POSITION_AUX0 + 14] = "aux14",
	[CHANNEL_POSITION_AUX0 + 15] = "aux15",
	[CHANNEL_POSITION_AUX0 + 16] = "aux16",
	[CHANNEL_POSITION_AUX0 + 17] = "aux17",
	[CHANNEL_POSITION_AUX0 + 18] = "aux18",
	[CHANNEL_POSITION_AUX0 + 19] = "aux19",
	[CHANNEL_POSITION_AUX0 + 20] = "aux20",
	[CHANNEL_POSITION_AUX0 + 21] = "aux21",
	[CHANNEL_POSITION_AUX0 + 22] = "aux22",
	[CHANNEL_POSITION_AUX0 + 23] = "aux23",
	[CHANNEL_POSITION_AUX0 + 24] = "aux24",
	[CHANNEL_POSITION_AUX0 + 25] = "aux25",
	[CHANNEL_POSITION_AUX0 + 26] = "aux26",
	[CHANNEL_POSITION_AUX0 + 27] = "aux27",
	[CHANNEL_POSITION_AUX0 + 28] = "aux28",
	[CHANNEL_POSITION_AUX0 + 29] = "aux29",
	[CHANNEL_POSITION_AUX0 + 30] = "aux30",
	[CHANNEL_POSITION_AUX0 + 31] = "aux31",

	[CHANNEL_POSITION_TOP_CENTER] = "top-center",

	[CHANNEL_POSITION_TOP_FRONT_LEFT] = "top-front-left",
	[CHANNEL_POSITION_TOP_FRONT_RIGHT] = "top-front-right",
	[CHANNEL_POSITION_TOP_FRONT_CENTER] = "top-front-center",

	[CHANNEL_POSITION_TOP_REAR_LEFT] = "top-rear-left",
	[CHANNEL_POSITION_TOP_REAR_RIGHT] = "top-rear-right",
	[CHANNEL_POSITION_TOP_REAR_CENTER] = "top-rear-center",
};

const char *format_name(uint32_t format)
{
	if (format >= SAMPLE_MAX)
		return "invalid";
	return audio_formats[format].name;
}

uint32_t format_paname2pa(const char *name, size_t size)
{
	size_t i;
	for (i = 0; i < N_ELEMENTS(audio_formats); i++) {
		const struct format *f = &audio_formats[i];
		if (f->name != NULL &&
		    strncasecmp(name, f->name, size) == 0 &&
		    strlen(f->name) == size)
			return f->pa;
	}
	return (uint32_t)SAMPLE_INVALID;
}

uint32_t sample_spec_sample_size(const struct sample_spec *ss)
{
	if (ss->format >= SAMPLE_MAX)
		return 0;
	return audio_formats[ss->format].size;
}

uint32_t sample_spec_frame_size(const struct sample_spec *ss)
{
	return sample_spec_sample_size(ss) * ss->channels;
}

void sample_spec_silence(const struct sample_spec *ss, void *data, size_t size)
{
	switch (ss->format) {
	case SAMPLE_U8:
		memset(data, 0x80, size);
		break;
	case SAMPLE_ALAW:
		memset(data, 0x80 ^ 0x55, size);
		break;
	case SAMPLE_ULAW:
		memset(data, 0x00 ^ 0xff, size);
		break;
	default:
		memset(data, 0, size);
		break;
	}
}

bool sample_spec_valid(const struct sample_spec *ss)
{
	return (sample_spec_frame_size(ss) > 0 &&
	    ss->rate > 0 && ss->rate <= RATE_MAX &&
	    ss->channels > 0 && ss->channels <= CHANNELS_MAX);
}

const char *channel_paname(uint32_t channel)
{
	if (channel >= CHANNEL_POSITION_MAX || audio_channels[channel] == NULL)
		return "aux0";
	return audio_channels[channel];
}

#define streqn(a,s,b) (strlen(b) == (s) && strncmp((a),(b),(s)) == 0)

uint32_t channel_paname2pa(const char *name, size_t size)
{
	uint32_t i;

	if (streqn(name, size, "left"))
		return CHANNEL_POSITION_FRONT_LEFT;
	else if (streqn(name, size, "right"))
		return CHANNEL_POSITION_FRONT_RIGHT;
	else if (streqn(name, size, "center"))
		return CHANNEL_POSITION_FRONT_CENTER;
	else if (streqn(name, size, "subwoofer"))
		return CHANNEL_POSITION_LFE;

	for (i = 0; i < CHANNEL_POSITION_MAX; i++) {
		if (audio_channels[i] != NULL && streqn(name, size, audio_channels[i]))
			return i;
	}
	return (uint32_t)CHANNEL_POSITION_INVALID;
}

static void set_map(struct channel_map *map, uint8_t channels,
		const uint32_t *positions)
{
	uint8_t i;
	map->channels = channels;
	for (i = 0; i < channels; i++)
		map->map[i] = positions[i];
}

void channel_map_parse(const char *str, struct channel_map *map)
{
	static const uint32_t fl = CHANNEL_POSITION_FRONT_LEFT,
		fr = CHANNEL_POSITION_FRONT_RIGHT, fc = CHANNEL_POSITION_FRONT_CENTER,
		rl = CHANNEL_POSITION_REAR_LEFT, rr = CHANNEL_POSITION_REAR_RIGHT,
		lfe = CHANNEL_POSITION_LFE, sl = CHANNEL_POSITION_SIDE_LEFT,
		sr = CHANNEL_POSITION_SIDE_RIGHT;
	const char *p = str;
	size_t len;
	uint32_t channels = 0;

	if (strcmp(p, "stereo") == 0) {
		const uint32_t m[] = { fl, fr };
		set_map(map, 2, m);
	} else if (strcmp(p, "surround-21") == 0) {
		const uint32_t m[] = { fl, fr, lfe };
		set_map(map, 3, m);
	} else if (strcmp(p, "surround-40") == 0) {
		const uint32_t m[] = { fl, fr, rl, rr };
		set_map(map, 4, m);
	} else if (strcmp(p, "surround-41") == 0) {
		const uint32_t m[] = { fl, fr, rl, rr, lfe };
		set_map(map, 5, m);
	} else if (strcmp(p, "surround-50") == 0) {
		const uint32_t m[] = { fl, fr, rl, rr, fc };
		set_map(map, 5, m);
	} else if (strcmp(p, "surround-51") == 0) {
		const uint32_t m[] = { fl, fr, rl, rr, fc, lfe };
		set_map(map, 6, m);
	} else if (strcmp(p, "surround-71") == 0) {
		const uint32_t m[] = { fl, fr, rl, rr, fc, lfe, sl, sr };
		set_map(map, 8, m);
	} else {
		channels = map->channels = 0;
		while (*p && channels < CHANNELS_MAX) {
			uint32_t chname;

			if ((len = strcspn(p, ",")) == 0)
				break;
			chname = channel_paname2pa(p, len);
			if (chname == (uint32_t)CHANNEL_POSITION_INVALID)
				return;
			map->map[channels++] = chname;
			p += len + strspn(p+len, ",");
		}
		map->channels = channels;
	}
}

bool channel_map_valid(const struct channel_map *map)
{
	uint8_t i;
	if (map->channels == 0 || map->channels > CHANNELS_MAX)
		return false;
	for (i = 0; i < map->channels; i++)
		if (map->map[i] >= CHANNEL_POSITION_MAX)
			return false;
	return true;
}

void channel_map_default(struct channel_map *map, uint8_t channels)
{
	static const uint32_t layout[] = {
		CHANNEL_POSITION_FRONT_LEFT, CHANNEL_POSITION_FRONT_RIGHT,
		CHANNEL_POSITION_REAR_LEFT, CHANNEL_POSITION_REAR_RIGHT,
		CHANNEL_POSITION_FRONT_CENTER, CHANNEL_POSITION_LFE,
		CHANNEL_POSITION_SIDE_LEFT, CHANNEL_POSITION_SIDE_RIGHT
	};
	uint8_t i;

	if (channels > CHANNELS_MAX)
		channels = CHANNELS_MAX;
	map->channels = channels;
	if (channels == 1) {
		map->map[0] = CHANNEL_POSITION_MONO;
		return;
	}
	if (channels == 3) {
		map->map[0] = CHANNEL_POSITION_FRONT_LEFT;
		map->map[1] = CHANNEL_POSITION_FRONT_RIGHT;
		map->map[2] = CHANNEL_POSITION_FRONT_CENTER;
		return;
	}
	for (i = 0; i < channels; i++) {
		map->map[i] = i < N_ELEMENTS(layout) ? layout[i]
			: CHANNEL_POSITION_AUX0 + ((i - N_ELEMENTS(layout)) & 31);
	}
}

/* Renga: the JSON values of the format properties: a string ("s16le") or
 * a non-negative integer, nothing else (PipeWire uses spa_json) */
static bool json_string(const char *str, const char **start, size_t *len)
{
	size_t n;
	while (*str == ' ')
		str++;
	if (*str != '"')
		return false;
	n = strcspn(str + 1, "\"");
	if (str[1 + n] != '"')
		return false;
	*start = str + 1;
	*len = n;
	return true;
}

static uint32_t format_info_get_u32(const struct format_info *info, const char *key, uint32_t def)
{
	const char *str;
	char *end;
	unsigned long v;

	if ((str = props_get(info->props, key)) == NULL)
		return def;
	while (*str == ' ')
		str++;
	if (*str < '0' || *str > '9')
		return def;
	v = strtoul(str, &end, 10);
	if (v > 0xffffffffUL)
		return def;
	return (uint32_t)v;
}

int format_info_from_spec(struct format_info *info, const struct sample_spec *ss,
			  const struct channel_map *map)
{
	char value[1040];

	memset(info, 0, sizeof(*info));
	info->encoding = ENCODING_PCM;
	if ((info->props = (struct props *)malloc(sizeof(struct props))) == NULL)
		return -errno;
	props_init(info->props);

	snprintf(value, sizeof(value), "\"%s\"", format_name(ss->format));
	props_set(info->props, "format.sample_format", value);
	snprintf(value, sizeof(value), "%u", ss->rate);
	props_set(info->props, "format.rate", value);
	snprintf(value, sizeof(value), "%u", ss->channels);
	props_set(info->props, "format.channels", value);
	if (map && map->channels == ss->channels) {
		char chmap[1024] = "";
		int r;
		uint32_t i, o;

		for (i = 0, o = 0; i < map->channels; i++) {
			r = snprintf(chmap+o, sizeof(chmap)-o, "%s%s", i == 0 ? "" : ",",
					channel_paname(map->map[i]));
			if (r < 0 || o + r >= sizeof(chmap))
				return NEG_ERRNO(ENOSPC);
			o += r;
		}
		snprintf(value, sizeof(value), "\"%s\"", chmap);
		props_set(info->props, "format.channel_map", value);
	}
	return 0;
}

int format_info_to_spec(const struct format_info *info, struct sample_spec *ss,
			  struct channel_map *map)
{
	const char *str, *val;
	size_t len;
	uint32_t v;

	memset(ss, 0, sizeof(*ss));
	memset(map, 0, sizeof(*map));

	if (info->encoding != ENCODING_PCM)
		return NEG_ERRNO(ENOTSUP);
	if (info->props == NULL)
		return NEG_ERRNO(ENOENT);

	if ((str = props_get(info->props, "format.sample_format")) == NULL
	    || !json_string(str, &val, &len))
		return NEG_ERRNO(ENOTSUP);
	if ((ss->format = format_paname2pa(val, len)) == (uint32_t)SAMPLE_INVALID)
		return NEG_ERRNO(ENOTSUP);

	v = format_info_get_u32(info, "format.rate", 0);
	if (v == 0 || v > RATE_MAX)
		return NEG_ERRNO(ENOTSUP);
	ss->rate = v;

	v = format_info_get_u32(info, "format.channels", 0);
	if (v == 0 || v > CHANNELS_MAX)
		return NEG_ERRNO(ENOTSUP);
	ss->channels = (uint8_t)v;

	if ((str = props_get(info->props, "format.channel_map")) != NULL) {
		if (!json_string(str, &val, &len))
			return NEG_ERRNO(EINVAL);
		while (len > 0) {
			size_t n = strcspn(val, ",\"");
			if (n > len)
				n = len;
			if (n > 0) {
				if (map->channels >= CHANNELS_MAX)
					return NEG_ERRNO(EINVAL);
				map->map[map->channels++] = channel_paname2pa(val, n);
			}
			val += n;
			len -= n;
			if (len > 0) {
				val++;
				len--;
			}
		}
	}
	return 0;
}

void format_info_clear(struct format_info *info)
{
	if (info->props != NULL) {
		props_clear(info->props);
		free(info->props);
	}
	memset(info, 0, sizeof(*info));
}
