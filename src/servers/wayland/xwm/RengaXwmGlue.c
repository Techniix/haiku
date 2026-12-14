/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*	Batch 18 R12b: the C side of the X window manager. It keeps wlroots'
	struct wlr_xwayland for the ported xwm.c and shell.c, provides the
	wlr_surface stand-ins (renga-xwm-shim.h) for Xwayland's wl_surfaces,
	and passes what the window manager decides on to the C++ side
	(RengaXwmWindow.cpp) through renga-xwm.h, in plain C types.
*/

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <OS.h>

#include <wlr/xwayland.h>
#include "xwayland/xwm.h"

#include "renga-xwm.h"


static struct wlr_xwayland sXwayland;
static struct wlr_xwayland_server sServer;
static struct wlr_compositor sCompositor;
static bool sInitialized = false;
static struct wl_listener sNewSurface;
static struct wl_listener sClientDestroy;
static struct wl_listener sShellDestroy;


static void
handle_shell_destroy(struct wl_listener* listener, void* data)
{
	// with the display (the compositor quits)
	wl_list_remove(&sShellDestroy.link);
	sXwayland.shell_v1 = NULL;
}


// #pragma mark - log


static enum wlr_log_importance
log_level(void)
{
	static int level = -1;
	if (level < 0) {
		// RENGA_XWM_DEBUG=1 in the compositor's environment: everything
		const char* debug = getenv("RENGA_XWM_DEBUG");
		level = debug != NULL && debug[0] == '1' ? WLR_DEBUG : WLR_ERROR;
	}
	return (enum wlr_log_importance)level;
}


void
renga_xwm_log(enum wlr_log_importance level, const char* format, ...)
{
	if (level > log_level())
		return;
	char text[512];
	va_list args;
	va_start(args, format);
	vsnprintf(text, sizeof(text), format, args);
	va_end(args);
	fprintf(stderr, "wayland: xwm: %s\n", text);
}


enum wlr_log_importance
renga_xwm_log_verbosity(void)
{
	return log_level();
}


// #pragma mark - wlr_surface stand-ins


struct wlr_surface*
renga_xwm_surface_created(void* haikuSurface, struct wl_resource* resource)
{
	struct wlr_surface* surface = calloc(1, sizeof(*surface));
	if (surface == NULL)
		return NULL;
	surface->resource = resource;
	surface->haiku_surface = haikuSurface;
	wl_signal_init(&surface->events.commit);
	wl_signal_init(&surface->events.map);
	wl_signal_init(&surface->events.unmap);
	wl_signal_init(&surface->events.destroy);
	wlr_addon_set_init(&surface->addons);
	wl_list_init(&surface->role_resource_destroy.link);
	wlr_log(WLR_DEBUG, "surface %p created (resource %u)", surface,
		wl_resource_get_id(resource));
	if (sInitialized)
		wl_signal_emit_mutable(&sCompositor.events.new_surface, surface);
	return surface;
}


void
renga_xwm_surface_committed(struct wlr_surface* surface, bool hasBuffer)
{
	if (surface == NULL)
		return;
	surface->has_buffer = hasBuffer;
	if (surface->role != NULL && surface->role_resource != NULL
		&& surface->role->commit != NULL) {
		surface->role->commit(surface);
	}
	wl_signal_emit_mutable(&surface->events.commit, NULL);
	if (surface->mapped && !hasBuffer)
		wlr_surface_unmap(surface);
}


void
renga_xwm_surface_destroyed(struct wlr_surface* surface)
{
	if (surface == NULL)
		return;
	wlr_log(WLR_DEBUG, "surface %p destroyed (role %s, object %p)", surface,
		surface->role != NULL ? surface->role->name : "none",
		surface->role_resource);
	if (surface->mapped)
		wlr_surface_unmap(surface);
	if (surface->role_resource != NULL && surface->role != NULL
		&& surface->role->destroy != NULL) {
		surface->role->destroy(surface);
	}
	wl_list_remove(&surface->role_resource_destroy.link);
	wl_signal_emit_mutable(&surface->events.destroy, NULL);
	wlr_addon_set_finish(&surface->addons);
	free(surface);
}


struct wlr_surface*
wlr_surface_from_resource(struct wl_resource* resource)
{
	// RengaXwmSurfaces.cpp: the stand-in of a HaikuSurface's resource
	extern struct wlr_surface* renga_xwm_surface_from_resource(
		struct wl_resource* resource);
	return renga_xwm_surface_from_resource(resource);
}


bool
wlr_surface_has_buffer(struct wlr_surface* surface)
{
	return surface != NULL && surface->has_buffer;
}


void
wlr_surface_map(struct wlr_surface* surface)
{
	if (surface == NULL || surface->mapped)
		return;
	surface->mapped = true;
	wl_signal_emit_mutable(&surface->events.map, NULL);
}


void
wlr_surface_unmap(struct wlr_surface* surface)
{
	if (surface == NULL || !surface->mapped)
		return;
	surface->mapped = false;
	wl_signal_emit_mutable(&surface->events.unmap, NULL);
}


bool
wlr_surface_set_role(struct wlr_surface* surface,
	const struct wlr_surface_role* role, struct wl_resource* errorResource,
	uint32_t errorCode)
{
	if (surface == NULL) {
		wl_resource_post_error(errorResource, errorCode,
			"not a surface of Xwayland");
		return false;
	}
	if (surface->role != NULL && surface->role != role) {
		wl_resource_post_error(errorResource, errorCode,
			"the surface already has the role %s", surface->role->name);
		return false;
	}
	if (surface->role_resource != NULL) {
		wl_resource_post_error(errorResource, errorCode,
			"the surface already has a %s object", role->name);
		return false;
	}
	surface->role = role;
	return true;
}


static void
handle_role_resource_destroy(struct wl_listener* listener, void* data)
{
	struct wlr_surface* surface
		= wl_container_of(listener, surface, role_resource_destroy);
	wlr_log(WLR_DEBUG, "surface %p: its role object went", surface);
	if (surface->role != NULL && surface->role->destroy != NULL)
		surface->role->destroy(surface);
	surface->role_resource = NULL;
	wl_list_remove(&surface->role_resource_destroy.link);
	wl_list_init(&surface->role_resource_destroy.link);
}


void
wlr_surface_set_role_object(struct wlr_surface* surface,
	struct wl_resource* roleResource)
{
	surface->role_resource = roleResource;
	surface->role_resource_destroy.notify = handle_role_resource_destroy;
	wl_resource_add_destroy_listener(roleResource,
		&surface->role_resource_destroy);
}


// #pragma mark - windows


struct window_listeners {
	struct wlr_xwayland_surface* xsurface;
	struct wl_listener destroy;
	struct wl_listener associate;
	struct wl_listener dissociate;
	struct wl_listener map;
	struct wl_listener unmap;
	struct wl_listener request_configure;
	struct wl_listener request_fullscreen;
	struct wl_listener request_maximize;
	struct wl_listener request_minimize;
	struct wl_listener request_activate;
	struct wl_listener set_title;
	struct wl_listener set_geometry;
	bool shown;
};


static const char*
window_title(struct wlr_xwayland_surface* xsurface)
{
	return xsurface->title != NULL ? xsurface->title : "";
}


static bool
window_undecorated(struct wlr_xwayland_surface* xsurface)
{
	if ((xsurface->decorations
			& (WLR_XWAYLAND_SURFACE_DECORATIONS_NO_BORDER
				| WLR_XWAYLAND_SURFACE_DECORATIONS_NO_TITLE)) != 0) {
		return true;
	}
	static const enum wlr_xwayland_net_wm_window_type kFrameless[] = {
		WLR_XWAYLAND_NET_WM_WINDOW_TYPE_DESKTOP,
		WLR_XWAYLAND_NET_WM_WINDOW_TYPE_DOCK,
		WLR_XWAYLAND_NET_WM_WINDOW_TYPE_MENU,
		WLR_XWAYLAND_NET_WM_WINDOW_TYPE_SPLASH,
		WLR_XWAYLAND_NET_WM_WINDOW_TYPE_DROPDOWN_MENU,
		WLR_XWAYLAND_NET_WM_WINDOW_TYPE_POPUP_MENU,
		WLR_XWAYLAND_NET_WM_WINDOW_TYPE_TOOLTIP,
		WLR_XWAYLAND_NET_WM_WINDOW_TYPE_NOTIFICATION,
		WLR_XWAYLAND_NET_WM_WINDOW_TYPE_COMBO,
		WLR_XWAYLAND_NET_WM_WINDOW_TYPE_DND,
	};
	for (size_t i = 0; i < sizeof(kFrameless) / sizeof(kFrameless[0]); i++) {
		if (wlr_xwayland_surface_has_window_type(xsurface, kFrameless[i]))
			return true;
	}
	return false;
}


static void
show_window(struct window_listeners* listeners)
{
	struct wlr_xwayland_surface* xsurface = listeners->xsurface;
	if (listeners->shown || xsurface->surface == NULL)
		return;
	listeners->shown = true;
	struct renga_xwm_window_info info = {
		.x = xsurface->x,
		.y = xsurface->y,
		.width = xsurface->width,
		.height = xsurface->height,
		.override_redirect = xsurface->override_redirect,
		.undecorated = window_undecorated(xsurface),
		.modal = xsurface->modal,
		.fullscreen = xsurface->fullscreen,
		.maximized = xsurface->maximized_horz && xsurface->maximized_vert,
		.title = window_title(xsurface),
		.parent = xsurface->parent,
		.window_id = xsurface->window_id,
	};
	if (xsurface->size_hints != NULL) {
		if ((xsurface->size_hints->flags & XCB_ICCCM_SIZE_HINT_P_MIN_SIZE)
				!= 0) {
			info.min_width = xsurface->size_hints->min_width;
			info.min_height = xsurface->size_hints->min_height;
		}
		if ((xsurface->size_hints->flags & XCB_ICCCM_SIZE_HINT_P_MAX_SIZE)
				!= 0) {
			info.max_width = xsurface->size_hints->max_width;
			info.max_height = xsurface->size_hints->max_height;
		}
	}
	RengaXwmWindowMapped(xsurface, xsurface->surface->haiku_surface, &info);
}


static void
hide_window(struct window_listeners* listeners)
{
	if (!listeners->shown)
		return;
	listeners->shown = false;
	RengaXwmWindowUnmapped(listeners->xsurface);
}


static void
handle_map(struct wl_listener* listener, void* data)
{
	struct window_listeners* listeners
		= wl_container_of(listener, listeners, map);
	show_window(listeners);
}


static void
handle_unmap(struct wl_listener* listener, void* data)
{
	struct window_listeners* listeners
		= wl_container_of(listener, listeners, unmap);
	hide_window(listeners);
}


static void
handle_associate(struct wl_listener* listener, void* data)
{
	struct window_listeners* listeners
		= wl_container_of(listener, listeners, associate);
	struct wlr_surface* surface = listeners->xsurface->surface;
	wl_signal_add(&surface->events.map, &listeners->map);
	wl_signal_add(&surface->events.unmap, &listeners->unmap);
	// Xwayland may commit the window's buffer before the window manager
	// pairs the surface (the X and Wayland connections are separate), and
	// a window that does not change commits no more: map it now, as the
	// commit would have (xwm.c's handler maps on a commit with a buffer)
	if (!surface->mapped && wlr_surface_has_buffer(surface))
		wlr_surface_map(surface);
	else if (surface->mapped)
		show_window(listeners);
}


static void
handle_dissociate(struct wl_listener* listener, void* data)
{
	struct window_listeners* listeners
		= wl_container_of(listener, listeners, dissociate);
	hide_window(listeners);
	wl_list_remove(&listeners->map.link);
	wl_list_remove(&listeners->unmap.link);
	wl_list_init(&listeners->map.link);
	wl_list_init(&listeners->unmap.link);
}


static void
handle_request_configure(struct wl_listener* listener, void* data)
{
	struct window_listeners* listeners
		= wl_container_of(listener, listeners, request_configure);
	struct wlr_xwayland_surface_configure_event* event = data;
	if (!listeners->shown) {
		// not on screen yet: as asked
		wlr_xwayland_surface_configure(listeners->xsurface, event->x,
			event->y, event->width, event->height);
		return;
	}
	RengaXwmWindowConfigureRequest(listeners->xsurface, event->x, event->y,
		event->width, event->height);
}


static void
handle_set_geometry(struct wl_listener* listener, void* data)
{
	// override-redirect windows place themselves
	struct window_listeners* listeners
		= wl_container_of(listener, listeners, set_geometry);
	struct wlr_xwayland_surface* xsurface = listeners->xsurface;
	if (listeners->shown && xsurface->override_redirect) {
		RengaXwmWindowConfigureRequest(xsurface, xsurface->x, xsurface->y,
			xsurface->width, xsurface->height);
	}
}


static void
handle_request_fullscreen(struct wl_listener* listener, void* data)
{
	struct window_listeners* listeners
		= wl_container_of(listener, listeners, request_fullscreen);
	RengaXwmWindowRequestFullscreen(listeners->xsurface,
		listeners->xsurface->fullscreen);
}


static void
handle_request_maximize(struct wl_listener* listener, void* data)
{
	struct window_listeners* listeners
		= wl_container_of(listener, listeners, request_maximize);
	RengaXwmWindowRequestMaximize(listeners->xsurface,
		listeners->xsurface->maximized_horz
			|| listeners->xsurface->maximized_vert);
}


static void
handle_request_minimize(struct wl_listener* listener, void* data)
{
	struct window_listeners* listeners
		= wl_container_of(listener, listeners, request_minimize);
	struct wlr_xwayland_minimize_event* event = data;
	RengaXwmWindowRequestMinimize(listeners->xsurface, event->minimize);
}


static void
handle_request_activate(struct wl_listener* listener, void* data)
{
	struct window_listeners* listeners
		= wl_container_of(listener, listeners, request_activate);
	RengaXwmWindowRequestActivate(listeners->xsurface);
}


static void
handle_set_title(struct wl_listener* listener, void* data)
{
	struct window_listeners* listeners
		= wl_container_of(listener, listeners, set_title);
	if (listeners->shown) {
		RengaXwmWindowSetTitle(listeners->xsurface,
			window_title(listeners->xsurface));
	}
}


static void
handle_destroy(struct wl_listener* listener, void* data)
{
	struct window_listeners* listeners
		= wl_container_of(listener, listeners, destroy);
	hide_window(listeners);
	RengaXwmWindowDestroyed(listeners->xsurface);
	wl_list_remove(&listeners->destroy.link);
	wl_list_remove(&listeners->associate.link);
	wl_list_remove(&listeners->dissociate.link);
	wl_list_remove(&listeners->map.link);
	wl_list_remove(&listeners->unmap.link);
	wl_list_remove(&listeners->request_configure.link);
	wl_list_remove(&listeners->request_fullscreen.link);
	wl_list_remove(&listeners->request_maximize.link);
	wl_list_remove(&listeners->request_minimize.link);
	wl_list_remove(&listeners->request_activate.link);
	wl_list_remove(&listeners->set_title.link);
	wl_list_remove(&listeners->set_geometry.link);
	free(listeners);
}


static void
handle_new_surface(struct wl_listener* listener, void* data)
{
	struct wlr_xwayland_surface* xsurface = data;
	struct window_listeners* listeners = calloc(1, sizeof(*listeners));
	if (listeners == NULL)
		return;
	listeners->xsurface = xsurface;
	wl_list_init(&listeners->map.link);
	wl_list_init(&listeners->unmap.link);
	listeners->map.notify = handle_map;
	listeners->unmap.notify = handle_unmap;
#define LISTEN(name) \
	listeners->name.notify = handle_##name; \
	wl_signal_add(&xsurface->events.name, &listeners->name)
	LISTEN(destroy);
	LISTEN(associate);
	LISTEN(dissociate);
	LISTEN(request_configure);
	LISTEN(request_fullscreen);
	LISTEN(request_maximize);
	LISTEN(request_minimize);
	LISTEN(request_activate);
	LISTEN(set_title);
	LISTEN(set_geometry);
#undef LISTEN
}


// #pragma mark - lifetime


static bool
global_filter(const struct wl_client* client, const struct wl_global* global,
	void* data)
{
	// xwayland_shell_v1 is only for Xwayland's own client
	if (sXwayland.shell_v1 != NULL && global == sXwayland.shell_v1->global)
		return client != NULL && client == sServer.client;
	return true;
}


bool
renga_xwm_init(struct wl_display* display)
{
	if (sInitialized)
		return true;
	memset(&sXwayland, 0, sizeof(sXwayland));
	sXwayland.wl_display = display;
	sXwayland.server = &sServer;
	sXwayland.compositor = &sCompositor;
	sServer.options.terminate_delay = 10;
	wl_signal_init(&sCompositor.events.new_surface);
	wl_signal_init(&sCompositor.events.destroy);
	wl_signal_init(&sXwayland.events.destroy);
	wl_signal_init(&sXwayland.events.ready);
	wl_signal_init(&sXwayland.events.new_surface);
	wl_signal_init(&sXwayland.events.remove_startup_info);
	sXwayland.shell_v1 = wlr_xwayland_shell_v1_create(display, 1);
	if (sXwayland.shell_v1 == NULL)
		return false;
	sShellDestroy.notify = handle_shell_destroy;
	wl_signal_add(&sXwayland.shell_v1->events.destroy, &sShellDestroy);
	wl_display_set_global_filter(display, global_filter, NULL);
	sNewSurface.notify = handle_new_surface;
	wl_signal_add(&sXwayland.events.new_surface, &sNewSurface);
	sInitialized = true;
	return true;
}


static void
handle_client_destroy(struct wl_listener* listener, void* data)
{
	// Xwayland's connection is gone: no later client at the same address
	// may be taken for it
	wl_list_remove(&sClientDestroy.link);
	wl_list_init(&sClientDestroy.link);
	sServer.client = NULL;
}


void
renga_xwm_set_client(struct wl_client* client)
{
	if (sClientDestroy.notify == NULL) {
		sClientDestroy.notify = handle_client_destroy;
		wl_list_init(&sClientDestroy.link);
	}
	wl_list_remove(&sClientDestroy.link);
	wl_list_init(&sClientDestroy.link);
	sServer.client = client;
	if (client != NULL)
		wl_client_add_destroy_listener(client, &sClientDestroy);
	if (sXwayland.shell_v1 != NULL)
		wlr_xwayland_shell_v1_set_client(sXwayland.shell_v1, client);
}


struct wl_client*
renga_xwm_client(void)
{
	return sServer.client;
}


bool
renga_xwm_start(int wmFd)
{
	if (!sInitialized) {
		close(wmFd);
		return false;
	}
	renga_xwm_stop();
	sXwayland.xwm = xwm_create(&sXwayland, wmFd);
	if (sXwayland.xwm == NULL) {
		wlr_log(WLR_ERROR, "the window manager could not connect");
		return false;
	}
	// the clipboard (RengaXwmSelection.c): as wlroots does when its server
	// is ready
	extern struct wlr_seat* renga_xwm_seat(void);
	xwm_set_seat(sXwayland.xwm, renga_xwm_seat());
	// fix/xwm-stall: xwm_create()'s round trips may have read the first
	// clients' events (a MapRequest) into xcb's queue
	xwm_dispatch_queued(sXwayland.xwm);
	return true;
}


void
renga_xwm_dispatch_queued(void)
{
	if (sXwayland.xwm != NULL)
		xwm_dispatch_queued(sXwayland.xwm);
}


void
renga_xwm_stop(void)
{
	if (sXwayland.xwm != NULL) {
		xwm_destroy(sXwayland.xwm);
		sXwayland.xwm = NULL;
	}
}


// #pragma mark - window operations


void
renga_xwm_window_configure(renga_xwm_window* window, int16_t x, int16_t y,
	uint16_t width, uint16_t height)
{
	wlr_xwayland_surface_configure(window, x, y, width, height);
}


void
renga_xwm_window_activate(renga_xwm_window* window, bool activated)
{
	wlr_xwayland_surface_activate(window, activated);
	if (activated) {
		wlr_xwayland_surface_restack(window, NULL, XCB_STACK_MODE_ABOVE);
	}
}


void
renga_xwm_window_close(renga_xwm_window* window)
{
	wlr_xwayland_surface_close(window);
}


void
renga_xwm_window_set_fullscreen(renga_xwm_window* window, bool fullscreen)
{
	wlr_xwayland_surface_set_fullscreen(window, fullscreen);
}


void
renga_xwm_window_set_maximized(renga_xwm_window* window, bool maximized)
{
	wlr_xwayland_surface_set_maximized(window, maximized, maximized);
}


void
renga_xwm_window_set_minimized(renga_xwm_window* window, bool minimized)
{
	wlr_xwayland_surface_set_minimized(window, minimized);
}
