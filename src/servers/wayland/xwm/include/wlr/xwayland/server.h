/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef WLR_XWAYLAND_SERVER_H
#define WLR_XWAYLAND_SERVER_H

#include <wayland-server-core.h>

/*	Renga: what the window manager ported from wlroots reads of wlroots'
	struct wlr_xwayland_server. Renga starts Xwayland itself
	(src/servers/wayland/XWayland.cpp), not through wlroots' server.c.
*/
struct wlr_xwayland_server {
	struct wl_client *client;
		// Xwayland's own Wayland connection
	struct {
		int terminate_delay;
			// seconds; > 0: Xwayland ends after its last client
	} options;
};

#endif
