/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

#include "props.h"
#include "defs.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>


void
props_init(struct props *props)
{
	props->n_items = 0;
}


void
props_clear(struct props *props)
{
	unsigned i;
	for (i = 0; i < props->n_items; i++) {
		free(props->items[i].key);
		free(props->items[i].value);
	}
	props->n_items = 0;
}


int
props_set(struct props *props, const char *key, const char *value)
{
	unsigned i;
	char *copy = NULL;

	if (value != NULL && (copy = strdup(value)) == NULL)
		return NEG_ERRNO(ENOMEM);

	for (i = 0; i < props->n_items; i++) {
		if (strcmp(props->items[i].key, key) != 0)
			continue;
		free(props->items[i].value);
		if (copy != NULL) {
			props->items[i].value = copy;
			return 1;
		}
		free(props->items[i].key);
		props->items[i] = props->items[--props->n_items];
		return 1;
	}
	if (copy == NULL)
		return 0;
	if (props->n_items >= PROPS_MAX_ITEMS) {
		free(copy);
		return NEG_ERRNO(ENOSPC);
	}
	if ((props->items[props->n_items].key = strdup(key)) == NULL) {
		free(copy);
		return NEG_ERRNO(ENOMEM);
	}
	props->items[props->n_items++].value = copy;
	return 1;
}


const char *
props_get(const struct props *props, const char *key)
{
	unsigned i;
	for (i = 0; i < props->n_items; i++) {
		if (strcmp(props->items[i].key, key) == 0)
			return props->items[i].value;
	}
	return NULL;
}


int
props_update(struct props *to, const struct props *from)
{
	unsigned i;
	int res;
	for (i = 0; i < from->n_items; i++) {
		if ((res = props_set(to, from->items[i].key,
				from->items[i].value)) < 0)
			return res;
	}
	return 0;
}
