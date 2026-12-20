/* PipeWire */
/* SPDX-FileCopyrightText: Copyright © 2020 Wim Taymans */
/* SPDX-License-Identifier: MIT */

/*
 * Renga: adapted for pulse_server from PipeWire's
 * src/modules/module-protocol-pulse/pulse-server.c
 * (frac_to_bytes_round_up(), clamp_latency(), fix_playback_buffer_attr())
 * and stream.c (stream_prebuf_active(), stream_pop_missing()) at commit
 * 9badfb1aab321279029797b7881e4cb4e87e8493 (MIT, see
 * docs/THIRD-PARTY-IMPORTS.md). Changes: a struct playback_buffer of its
 * own in the place of struct stream; PipeWire's configurable defaults are
 * the constants below; no logging, no PipeWire stream properties.
 */

#include "playback.h"

#include "defs.h"

struct fraction {
	uint32_t num;
	uint32_t denom;
};

/* PipeWire's DEFAULT_MIN_REQ, DEFAULT_DEFAULT_REQ, DEFAULT_DEFAULT_TLENGTH,
 * DEFAULT_MIN_QUANTUM and its default quantum limit */
static const struct fraction kMinReq = { 256, 48000 };
static const struct fraction kDefaultReq = { 960, 48000 };
static const struct fraction kDefaultTLength = { 96000, 48000 };
static const struct fraction kMinQuantum = { 256, 48000 };
static const uint32_t kQuantumLimit = 8192;

#ifndef MIN
#define MIN(a,b)	((a) < (b) ? (a) : (b))
#endif
#define MAX(a,b)	((a) > (b) ? (a) : (b))
#define CLAMP(v,lo,hi)	((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define ROUND_DOWN(v,n)	((v) - ((v) % (n)))
#define ROUND_UP(v,n)	ROUND_DOWN((v) + (n) - 1, (n))

static uint32_t frac_to_bytes_round_up(struct fraction val, const struct sample_spec *ss)
{
	uint64_t u;
	u = (uint64_t) (val.num * 1000000UL * (uint64_t) ss->rate) / val.denom;
	u = (u + 1000000UL - 1) / 1000000UL;
	u *= sample_spec_frame_size(ss);
	return (uint32_t) u;
}

static void clamp_latency(struct fraction *lat)
{
	if (lat->num * kMinQuantum.denom / lat->denom < kMinQuantum.num)
		lat->num = (kMinQuantum.num * lat->denom +
				(kMinQuantum.denom -1)) / kMinQuantum.denom;
}

uint64_t playback_set_buffer_attr(struct playback_buffer *s,
		struct buffer_attr *attr)
{
	uint32_t frame_size, max_prebuf, minreq, latency, max_latency, maxlength;
	struct fraction lat;

	if ((frame_size = s->frame_size) == 0)
		frame_size = sample_spec_frame_size(&s->ss);
	if (frame_size == 0)
		frame_size = 4;

	maxlength = ROUND_DOWN(MAXLENGTH, frame_size);

	minreq = frac_to_bytes_round_up(kMinReq, &s->ss);
	max_latency = kQuantumLimit * frame_size;

	if (attr->maxlength == (uint32_t) -1 || attr->maxlength > maxlength)
		attr->maxlength = maxlength;
	else
		attr->maxlength = ROUND_DOWN(attr->maxlength, frame_size);
	/* Renga: never below one frame (a client's maxlength of 0) */
	attr->maxlength = MAX(attr->maxlength, frame_size);

	minreq = MIN(minreq, attr->maxlength);

	if (attr->tlength == (uint32_t) -1)
		attr->tlength = frac_to_bytes_round_up(kDefaultTLength, &s->ss);
	attr->tlength = CLAMP(attr->tlength, minreq, attr->maxlength);
	attr->tlength = ROUND_UP(attr->tlength, frame_size);

	if (attr->minreq == (uint32_t) -1) {
		uint32_t process = frac_to_bytes_round_up(kDefaultReq, &s->ss);
		/* With low-latency, tlength/4 gives a decent default in all of traditional,
		 * adjust latency and early request modes. */
		uint32_t m = attr->tlength / 4;
		m = ROUND_DOWN(m, frame_size);
		attr->minreq = MIN(process, m);
	}
	attr->minreq = MAX(attr->minreq, minreq);

	if (attr->tlength < attr->minreq+frame_size)
		attr->tlength = MIN(attr->minreq + frame_size, attr->maxlength);

	if (s->early_requests) {
		latency = attr->minreq;
	} else if (s->adjust_latency) {
		if (attr->tlength > attr->minreq * 2)
			latency = MIN(max_latency, (attr->tlength - attr->minreq * 2) / 2);
		else
			latency = attr->minreq;

		latency = ROUND_DOWN(latency, frame_size);

		if (attr->tlength >= latency)
			attr->tlength -= latency;
	} else {
		if (attr->tlength > attr->minreq * 2)
			latency = MIN(max_latency, attr->tlength - attr->minreq * 2);
		else
			latency = attr->minreq;
	}

	if (attr->tlength < latency + 2 * attr->minreq)
		attr->tlength = MIN(latency + 2 * attr->minreq, attr->maxlength);

	attr->minreq = ROUND_DOWN(attr->minreq, frame_size);
	if (attr->minreq <= 0) {
		attr->minreq = frame_size;
		attr->tlength += frame_size*2;
	}
	if (attr->tlength <= attr->minreq)
		attr->tlength = MIN(attr->minreq*2 + frame_size, attr->maxlength);

	max_prebuf = attr->tlength + frame_size - attr->minreq;
	if (attr->prebuf == (uint32_t) -1 || attr->prebuf > max_prebuf)
		attr->prebuf = max_prebuf;
	attr->prebuf = ROUND_DOWN(attr->prebuf, frame_size);

	attr->fragsize = 0;

	lat.num = latency / frame_size;
	lat.denom = s->ss.rate > 0 ? s->ss.rate : 48000;
	clamp_latency(&lat);

	s->attr = *attr;
	if (s->attr.prebuf > 0)
		s->in_prebuf = true;

	return (uint64_t)lat.num * 1000000ULL / lat.denom;
}

static bool prebuf_active(struct playback_buffer *s, int64_t avail)
{
	if (s->in_prebuf) {
		if (avail >= (int64_t) s->attr.prebuf)
			s->in_prebuf = false;
	} else {
		if (s->attr.prebuf > 0 && avail <= 0)
			s->in_prebuf = true;
	}
	return s->in_prebuf;
}

uint32_t playback_pop_missing(struct playback_buffer *s, int64_t avail)
{
	int64_t missing;

	missing = s->attr.tlength;
	missing -= s->requested;
	missing -= avail;

	if (missing <= 0)
		return 0;

	if (missing < s->attr.minreq && !prebuf_active(s, avail))
		return 0;

	s->requested += missing;

	return (uint32_t)missing;
}
