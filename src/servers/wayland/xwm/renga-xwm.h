/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef RENGA_XWM_H
#define RENGA_XWM_H

/*	Batch 18 R12b: the X window manager for Xwayland, between the C side
	(RengaXwmGlue.c: wlroots' xwm.c and shell.c ported, through
	renga-xwm-shim.h) and the compositor's C++ side (RengaXwmWindow.cpp:
	Renga windows for X windows, XWayland.cpp: the Xwayland process).
	Plain C types only: wlroots' headers cannot be read as C++ (a member
	named "class").

	Everything here runs on the compositor's Wayland looper thread.
*/

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct wl_display;
struct wl_client;
struct wl_resource;
struct wlr_surface;
struct wlr_xwayland_surface;

typedef struct wlr_xwayland_surface renga_xwm_window;


// #pragma mark - called by the C++ side

//! Once, at the compositor's start: the xwayland_shell_v1 global (only
//! Xwayland's own client may bind it)
bool renga_xwm_init(struct wl_display* display);

//! Xwayland's Wayland client, from its start until it ends (NULL)
void renga_xwm_set_client(struct wl_client* client);
struct wl_client* renga_xwm_client(void);

//! Xwayland is ready (its -displayfd said so): the window manager connects
//! on \a wmFd (taken over in all cases)
bool renga_xwm_start(int wmFd);

//! Xwayland ended
void renga_xwm_stop(void);

/*!	fix/xwm-stall: handles X events that synchronous replies read into
	xcb's queue; on the Wayland looper, after each dispatch */
void renga_xwm_dispatch_queued(void);

//! A wl_surface of Xwayland's client was made; returns its stand-in
struct wlr_surface* renga_xwm_surface_created(void* haikuSurface,
	struct wl_resource* resource);
//! It was committed (\a hasBuffer: it has one now)
void renga_xwm_surface_committed(struct wlr_surface* surface, bool hasBuffer);
//! It is destroyed
void renga_xwm_surface_destroyed(struct wlr_surface* surface);

//! Window operations, in X root coordinates (= screen coordinates)
void renga_xwm_window_configure(renga_xwm_window* window, int16_t x,
	int16_t y, uint16_t width, uint16_t height);
void renga_xwm_window_activate(renga_xwm_window* window, bool activated);
void renga_xwm_window_close(renga_xwm_window* window);
void renga_xwm_window_set_fullscreen(renga_xwm_window* window,
	bool fullscreen);
void renga_xwm_window_set_maximized(renga_xwm_window* window, bool maximized);
void renga_xwm_window_set_minimized(renga_xwm_window* window, bool minimized);


// #pragma mark - implemented by the C++ side (RengaXwmWindow.cpp)

struct renga_xwm_window_info {
	int16_t x, y;
	uint16_t width, height;
	bool override_redirect;
		// menus, tooltips: no frame, placed where the client says
	bool undecorated;
		// Motif hints without a title, or a window type that has none
	bool modal;
	bool fullscreen;
	bool maximized;
	const char* title;
	renga_xwm_window* parent;
		// WM_TRANSIENT_FOR, or NULL
	uint32_t window_id;
	int32_t min_width, min_height, max_width, max_height;
		// 0: none
};

//! The X window's surface has its first buffer: show it
void RengaXwmWindowMapped(renga_xwm_window* window, void* haikuSurface,
	const struct renga_xwm_window_info* info);
//! Hidden (unmapped or withdrawn); the Renga window goes
void RengaXwmWindowUnmapped(renga_xwm_window* window);
//! Its title changed
void RengaXwmWindowSetTitle(renga_xwm_window* window, const char* title);
//! The client asks for (or, for override-redirect windows, sets) a geometry
void RengaXwmWindowConfigureRequest(renga_xwm_window* window, int16_t x,
	int16_t y, uint16_t width, uint16_t height);
//! The client asks for a state
void RengaXwmWindowRequestFullscreen(renga_xwm_window* window,
	bool fullscreen);
void RengaXwmWindowRequestMaximize(renga_xwm_window* window, bool maximized);
void RengaXwmWindowRequestMinimize(renga_xwm_window* window, bool minimized);
void RengaXwmWindowRequestActivate(renga_xwm_window* window);
//! The X window is gone
void RengaXwmWindowDestroyed(renga_xwm_window* window);


// #pragma mark - the clipboard (RengaXwmSelection.c, RengaXwmClipboard.cpp)

//! C++ -> C: the Haiku clipboard changed (not by the window manager)
void renga_xwm_clipboard_changed(bool hasText);

//! C -> C++: an X client pastes: write the Haiku clipboard's text to \a fd
//! and close it
void RengaXwmClipboardSend(int fd);
//! C -> C++: an X client copied: read its text from \a fd (until the end)
//! into the Haiku clipboard
void RengaXwmClipboardReceive(int fd);
//! C++: watch the Haiku clipboard (once) and offer its text to X
void RengaXwmClipboardStart(struct wl_display* display);

#ifdef __cplusplus
}
#endif

#endif	// RENGA_XWM_H
