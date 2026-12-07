/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef RENGA_XWM_SHIM_H
#define RENGA_XWM_SHIM_H

/*	Batch 18 R12b: the parts of wlroots' types that its X window manager
	(xwm.c, shell.c, addon.c and the selection code, ported from wlroots
	0.20.2, see docs/THIRD-PARTY-IMPORTS.md) uses, on Renga's compositor.
	Included first by every ported file (-include in the Jamfile). The
	wlr_surface here stands for a HaikuSurface of the Xwayland client; the
	glue in RengaXwm.cpp creates it, emits its signals and shows the X
	windows as Renga windows.
*/

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <wayland-server-core.h>
#include <wayland-server-protocol.h>

#define WLR_PRIVATE
#define WLR_USE_UNSTABLE 1
#define HAVE_XCB_ERRORS 0

#ifdef __cplusplus
extern "C" {
#endif


// #pragma mark - log (wlr/util/log.h)

enum wlr_log_importance {
	WLR_SILENT = 0,
	WLR_ERROR = 1,
	WLR_INFO = 2,
	WLR_DEBUG = 3,
};

void renga_xwm_log(enum wlr_log_importance level, const char* format, ...)
	__attribute__((format(printf, 2, 3)));
enum wlr_log_importance renga_xwm_log_verbosity(void);

#define wlr_log(level, format, ...) \
	renga_xwm_log(level, format, ##__VA_ARGS__)
#define wlr_log_errno(level, format, ...) \
	renga_xwm_log(level, format ": %s", ##__VA_ARGS__, strerror(errno))
#define wlr_log_get_verbosity() renga_xwm_log_verbosity()


// #pragma mark - edges (wlr/util/edges.h)

enum wlr_edges {
	WLR_EDGE_NONE = 0,
	WLR_EDGE_TOP = 1 << 0,
	WLR_EDGE_BOTTOM = 1 << 1,
	WLR_EDGE_LEFT = 1 << 2,
	WLR_EDGE_RIGHT = 1 << 3,
};


// #pragma mark - addons (wlr/util/addon.h, ported as is)

#include <wlr/util/addon.h>


// #pragma mark - surfaces (wlr/types/wlr_compositor.h, reduced)

struct wlr_surface;
struct wlr_seat_client;

struct wlr_surface_role {
	const char* name;
	void (*commit)(struct wlr_surface* surface);
	void (*destroy)(struct wlr_surface* surface);
};

/*!	A wl_surface of the Xwayland client. "mapped" follows wlroots: a
	surface with a role is mapped once it has a buffer.
*/
struct wlr_surface {
	struct wl_resource* resource;
	bool mapped;
	bool has_buffer;

	const struct wlr_surface_role* role;
	struct wl_resource* role_resource;
	struct wl_listener role_resource_destroy;
		// as wlroots: the role object's end ends the role's state

	struct {
		struct wl_signal commit;
		struct wl_signal map;
		struct wl_signal unmap;
		struct wl_signal destroy;
	} events;

	struct wlr_addon_set addons;
	void* data;

	void* haiku_surface;
		// Renga: the HaikuSurface
};

struct wlr_compositor {
	struct {
		struct wl_signal new_surface;	// struct wlr_surface
		struct wl_signal destroy;
	} events;
};

struct wlr_surface* wlr_surface_from_resource(struct wl_resource* resource);
bool wlr_surface_has_buffer(struct wlr_surface* surface);
void wlr_surface_map(struct wlr_surface* surface);
void wlr_surface_unmap(struct wlr_surface* surface);
bool wlr_surface_set_role(struct wlr_surface* surface,
	const struct wlr_surface_role* role, struct wl_resource* error_resource,
	uint32_t error_code);
void wlr_surface_set_role_object(struct wlr_surface* surface,
	struct wl_resource* role_resource);


// #pragma mark - boxes (wlr/util/box.h)

struct wlr_box {
	int x, y;
	int width, height;
};


// #pragma mark - data sources and the seat (wlr_data_device.h,
// wlr_primary_selection.h, wlr_seat.h, reduced)

/*	Renga: the "seat selection" of wlroots is the Haiku clipboard. The seat
	here only holds the current source; RengaXwmGlue.c copies an X
	CLIPBOARD source to the Haiku clipboard when an X client takes it
	(the user copied), and offers the Haiku clipboard to X as a source
	that RengaXwmClipboard.cpp reads only when an X client pastes. The
	PRIMARY selection and drag and drop are not bridged.
*/

struct wlr_data_source;
struct wlr_primary_selection_source;
struct wlr_drag;
struct wlr_buffer;

struct wlr_data_source_impl {
	void (*send)(struct wlr_data_source* source, const char* mime_type,
		int32_t fd);
	void (*accept)(struct wlr_data_source* source, uint32_t serial,
		const char* mime_type);
	void (*destroy)(struct wlr_data_source* source);
};

struct wlr_data_source {
	const struct wlr_data_source_impl* impl;
	struct wl_array mime_types;	// char*
	int32_t actions;
	bool accepted;
	struct {
		struct wl_signal destroy;
	} events;
};

struct wlr_primary_selection_source_impl {
	void (*send)(struct wlr_primary_selection_source* source,
		const char* mime_type, int fd);
	void (*destroy)(struct wlr_primary_selection_source* source);
};

struct wlr_primary_selection_source {
	const struct wlr_primary_selection_source_impl* impl;
	struct wl_array mime_types;
	struct {
		struct wl_signal destroy;
	} events;
	void* data;
};

struct wlr_seat {
	struct wlr_data_source* selection_source;
	struct wlr_primary_selection_source* primary_selection_source;
	struct wlr_data_source* drag_source;
	struct {
		struct wl_signal set_selection;
		struct wl_signal set_primary_selection;
		struct wl_signal start_drag;
	} events;
};

void wlr_data_source_init(struct wlr_data_source* source,
	const struct wlr_data_source_impl* impl);
void wlr_data_source_send(struct wlr_data_source* source,
	const char* mime_type, int32_t fd);
void wlr_data_source_destroy(struct wlr_data_source* source);
void wlr_seat_set_selection(struct wlr_seat* seat,
	struct wlr_data_source* source, uint32_t serial);
void wlr_seat_request_set_selection(struct wlr_seat* seat,
	struct wlr_seat_client* client, struct wlr_data_source* source,
	uint32_t serial);

void wlr_primary_selection_source_init(
	struct wlr_primary_selection_source* source,
	const struct wlr_primary_selection_source_impl* impl);
void wlr_primary_selection_source_send(
	struct wlr_primary_selection_source* source, const char* mime_type,
	int fd);
void wlr_primary_selection_source_destroy(
	struct wlr_primary_selection_source* source);
void wlr_seat_set_primary_selection(struct wlr_seat* seat,
	struct wlr_primary_selection_source* source, uint32_t serial);
void wlr_seat_request_set_primary_selection(struct wlr_seat* seat,
	struct wlr_seat_client* client,
	struct wlr_primary_selection_source* source, uint32_t serial);


#ifdef __cplusplus
}
#endif

#endif	// RENGA_XWM_SHIM_H
