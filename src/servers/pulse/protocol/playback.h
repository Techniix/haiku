/* PipeWire */
/* SPDX-FileCopyrightText: Copyright © 2020 Wim Taymans */
/* SPDX-License-Identifier: MIT */

/*
 * Renga: the playback buffer rules of PipeWire's
 * src/modules/module-protocol-pulse/pulse-server.c
 * (fix_playback_buffer_attr()) and stream.c (stream_pop_missing(),
 * stream_prebuf_active()) at commit
 * 9badfb1aab321279029797b7881e4cb4e87e8493 (MIT, see
 * docs/THIRD-PARTY-IMPORTS.md), on a small state of their own instead of
 * PipeWire's struct stream. PipeWire's defaults (pulse.min.req,
 * pulse.default.req, pulse.default.tlength, pulse.min.quantum, the
 * quantum limit) are constants here.
 */

#ifndef PULSE_SERVER_PLAYBACK_H
#define PULSE_SERVER_PLAYBACK_H

#include <stdbool.h>
#include <stdint.h>

#include "format.h"

#ifdef __cplusplus
extern "C" {
#endif

struct buffer_attr {
	uint32_t maxlength;
	uint32_t tlength;
	uint32_t prebuf;
	uint32_t minreq;
	uint32_t fragsize;
};

struct playback_buffer {
	struct sample_spec ss;
	uint32_t frame_size;
	struct buffer_attr attr;
	bool adjust_latency;
	bool early_requests;
	/* bytes asked for with REQUEST and not yet received */
	int64_t requested;
	bool in_prebuf;
};

/* fixes \a attr (-1: the default) like PulseAudio and PipeWire do and
 * stores it; returns the configured latency in microseconds */
uint64_t playback_set_buffer_attr(struct playback_buffer *s,
		struct buffer_attr *attr);

/* how many bytes to ask the client for, given the bytes queued
 * (write index - read index); 0 for none. Counts them as requested. */
uint32_t playback_pop_missing(struct playback_buffer *s, int64_t avail);

#ifdef __cplusplus
}
#endif

#endif
