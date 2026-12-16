/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef PULSE_SERVER_PROPS_H
#define PULSE_SERVER_PROPS_H

/*!	A Pulse property list (proplist): string keys with string values, in
	the place of PipeWire's pw_properties for the adapted message.c. Values
	are kept as received (a NUL-terminated string; Pulse allows arbitrary
	bytes, which are dropped, as PipeWire does). Bounded: at most
	PROPS_MAX_ITEMS keys; a key or value over MAX_TAG_SIZE is refused.
*/

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROPS_MAX_ITEMS	128

struct props_item {
	char *key;
	char *value;
};

struct props {
	struct props_item items[PROPS_MAX_ITEMS];
	unsigned n_items;
};

void props_init(struct props *props);
void props_clear(struct props *props);
/* sets (value NULL: removes) a key; -ENOSPC when full, -ENOMEM */
int props_set(struct props *props, const char *key, const char *value);
const char *props_get(const struct props *props, const char *key);
/* copies every key of \a from into \a to (PA_UPDATE_REPLACE) */
int props_update(struct props *to, const struct props *from);

#ifdef __cplusplus
}
#endif

#endif /* PULSE_SERVER_PROPS_H */
