/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * The library dynamic.c loads with dlopen() (batch 18, roadmap R13b PR 5;
 * /opt/renguin-tests/i386/libplugin32.so in the multiarch Debian root):
 * relocated by ld-linux.so.2 at a base it chooses, with a thread-local
 * variable of its own (dynamic TLS: ___tls_get_addr through %gs).
 */

static __thread int sPluginValue = 5;

int
plugin_value(int add)
{
	sPluginValue += add;
	return sPluginValue;
}
