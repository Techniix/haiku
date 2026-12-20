/* PipeWire */
/* SPDX-FileCopyrightText: Copyright © 2020 Wim Taymans */
/* SPDX-License-Identifier: MIT */

/*
 * Renga: adapted for pulse_server (src/servers/pulse) from PipeWire's
 * src/modules/module-protocol-pulse/message.h at commit
 * 9badfb1aab321279029797b7881e4cb4e87e8493 (MIT, see
 * docs/THIRD-PARTY-IMPORTS.md). Changes: a message is a plain growable
 * buffer owned by its user (no list link, no pool, no message types);
 * message_init()/message_clear() in the place of message_alloc()/
 * message_free(); no message_dump().
 */

#ifndef PULSE_SERVER_MESSAGE_H
#define PULSE_SERVER_MESSAGE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct message {
	uint32_t allocated;
	uint32_t length;
	uint32_t offset;
	uint8_t *data;
};

enum {
	TAG_INVALID = 0,
	TAG_STRING = 't',
	TAG_STRING_NULL = 'N',
	TAG_U32 = 'L',
	TAG_U8 = 'B',
	TAG_U64 = 'R',
	TAG_S64 = 'r',
	TAG_SAMPLE_SPEC = 'a',
	TAG_ARBITRARY = 'x',
	TAG_BOOLEAN_TRUE = '1',
	TAG_BOOLEAN_FALSE = '0',
	TAG_BOOLEAN = TAG_BOOLEAN_TRUE,
	TAG_TIMEVAL = 'T',
	TAG_USEC = 'U'  /* 64bit unsigned */,
	TAG_CHANNEL_MAP = 'm',
	TAG_CVOLUME = 'v',
	TAG_PROPLIST = 'P',
	TAG_VOLUME = 'V',
	TAG_FORMAT_INFO = 'f',
};

void message_init(struct message *m);
void message_clear(struct message *m);
/* makes room for \a size bytes of data (length = size, offset = 0) */
int message_reset(struct message *m, uint32_t size);
int message_get(struct message *m, ...);
int message_put(struct message *m, ...);

#ifdef __cplusplus
}
#endif

#endif /* PULSE_SERVER_MESSAGE_H */
