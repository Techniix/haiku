/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#pragma once


struct wl_display;


// Batch 18 R12: X11 programs through Xwayland, started on demand.
// See XWayland.cpp.
void XWaylandInit(struct wl_display* display, const char* runtimeDir);
void XWaylandExited(int status);
void XWaylandResetStartLimit();
	// on the looper thread, from ServerHandler (xwaylandExitedMsg)
void XWaylandShutdown();
