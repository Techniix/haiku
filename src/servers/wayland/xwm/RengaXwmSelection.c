/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*	Batch 18 R12b: the X CLIPBOARD and the Haiku clipboard. wlroots' selection
	code (selection/, ported) speaks to a "seat selection"; here that is the
	Haiku clipboard:

	- the client of the focused X window takes CLIPBOARD (the user
	  copied): the X source becomes the seat's selection, and its text is
	  copied to the Haiku clipboard at once (RengaXwmClipboard.cpp), which
	  native and Wayland programs paste from;
	- the Haiku clipboard changes (a native or Wayland program copied):
	  the window manager takes CLIPBOARD for a source that reads the Haiku
	  clipboard only when an X client asks for it (a paste).

	Both ways only for the client of the focused X window (review of
	#134), judged by the client part of the window the request names.
	That keeps casual background clients out but is no boundary: an X
	client may name another client's window (requestor or owner); the
	real check needs an Xwayland patch (R12c). Unfinished pastes are
	limited (4 per client, 16 in all) and end after 10 s (outgoing.c).

	Text only (UTF8_STRING, TEXT, text/plain). PRIMARY and drag and drop
	are not bridged.
*/

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <wlr/xwayland.h>
#include "xwayland/selection.h"
#include "xwayland/xwm.h"

#include "renga-xwm.h"


static struct wlr_seat sSeat;
static bool sSeatInitialized = false;


struct wlr_seat*
renga_xwm_seat(void)
{
	if (!sSeatInitialized) {
		wl_signal_init(&sSeat.events.set_selection);
		wl_signal_init(&sSeat.events.set_primary_selection);
		wl_signal_init(&sSeat.events.start_drag);
		sSeatInitialized = true;
	}
	return &sSeat;
}


// #pragma mark - which client (review of #134)


uint32_t
renga_xwm_client_of(struct wlr_xwm* xwm, xcb_window_t window)
{
	// the server gives each client a range of resource ids; the bits above
	// the mask name the client
	return window & ~xcb_get_setup(xwm->xcb_conn)->resource_id_mask;
}


bool
renga_xwm_is_focused_client(struct wlr_xwm* xwm, xcb_window_t window)
{
	return xwm->focus_surface != NULL && window != XCB_WINDOW_NONE
		&& renga_xwm_client_of(xwm, window)
			== renga_xwm_client_of(xwm, xwm->focus_surface->window_id);
}


// #pragma mark - drag and drop: not bridged (dnd.c is not ported)


int
xwm_handle_selection_client_message(struct wlr_xwm* xwm,
	xcb_client_message_event_t* event)
{
	return 0;
}


void
xwm_seat_handle_start_drag(struct wlr_xwm* xwm, struct wlr_drag* drag)
{
}


void
xwm_seat_unlink_drag_handlers(struct wlr_xwm* xwm)
{
}


// #pragma mark - data sources (after wlroots' types/data_device)


void
wlr_data_source_init(struct wlr_data_source* source,
	const struct wlr_data_source_impl* impl)
{
	memset(source, 0, sizeof(*source));
	source->impl = impl;
	wl_array_init(&source->mime_types);
	wl_signal_init(&source->events.destroy);
}


void
wlr_data_source_send(struct wlr_data_source* source, const char* mimeType,
	int32_t fd)
{
	source->impl->send(source, mimeType, fd);
}


void
wlr_data_source_destroy(struct wlr_data_source* source)
{
	if (source == NULL)
		return;
	wl_signal_emit_mutable(&source->events.destroy, source);
	char** type;
	wl_array_for_each(type, &source->mime_types) {
		free(*type);
	}
	wl_array_release(&source->mime_types);
	if (source->impl->destroy != NULL)
		source->impl->destroy(source);
}


void
wlr_primary_selection_source_init(struct wlr_primary_selection_source* source,
	const struct wlr_primary_selection_source_impl* impl)
{
	memset(source, 0, sizeof(*source));
	source->impl = impl;
	wl_array_init(&source->mime_types);
	wl_signal_init(&source->events.destroy);
}


void
wlr_primary_selection_source_send(struct wlr_primary_selection_source* source,
	const char* mimeType, int fd)
{
	source->impl->send(source, mimeType, fd);
}


void
wlr_primary_selection_source_destroy(
	struct wlr_primary_selection_source* source)
{
	if (source == NULL)
		return;
	wl_signal_emit_mutable(&source->events.destroy, source);
	char** type;
	wl_array_for_each(type, &source->mime_types) {
		free(*type);
	}
	wl_array_release(&source->mime_types);
	if (source->impl->destroy != NULL)
		source->impl->destroy(source);
}


// #pragma mark - the seat's selection


//! The text type to take from an X source, or NULL
static const char*
text_type(struct wlr_data_source* source)
{
	static const char* const kTypes[] = {"text/plain;charset=utf-8",
		"UTF8_STRING", "text/plain", "TEXT", "STRING"};
	for (size_t i = 0; i < sizeof(kTypes) / sizeof(kTypes[0]); i++) {
		char** type;
		wl_array_for_each(type, &source->mime_types) {
			if (strcmp(*type, kTypes[i]) == 0)
				return kTypes[i];
		}
	}
	return NULL;
}


void
wlr_seat_set_selection(struct wlr_seat* seat, struct wlr_data_source* source,
	uint32_t serial)
{
	if (seat->selection_source == source)
		return;
	struct wlr_data_source* old = seat->selection_source;
	seat->selection_source = source;
	if (old != NULL)
		wlr_data_source_destroy(old);
	wl_signal_emit_mutable(&seat->events.set_selection, seat);

	if (source != NULL && data_source_is_xwayland(source)) {
		// an X client copied: its text goes to the Haiku clipboard
		const char* type = text_type(source);
		int fds[2];
		if (type == NULL || pipe(fds) != 0)
			return;
		RengaXwmClipboardReceive(fds[0]);
		wlr_data_source_send(source, type, fds[1]);
			// (the X side closes fds[1] when the transfer is done)
	}
}


void
wlr_seat_request_set_selection(struct wlr_seat* seat,
	struct wlr_seat_client* client, struct wlr_data_source* source,
	uint32_t serial)
{
	wlr_seat_set_selection(seat, source, serial);
}


void
wlr_seat_set_primary_selection(struct wlr_seat* seat,
	struct wlr_primary_selection_source* source, uint32_t serial)
{
	// PRIMARY is not bridged: the source is only kept until the next one
	if (seat->primary_selection_source == source)
		return;
	struct wlr_primary_selection_source* old = seat->primary_selection_source;
	seat->primary_selection_source = source;
	if (old != NULL)
		wlr_primary_selection_source_destroy(old);
}


void
wlr_seat_request_set_primary_selection(struct wlr_seat* seat,
	struct wlr_seat_client* client,
	struct wlr_primary_selection_source* source, uint32_t serial)
{
	wlr_seat_set_primary_selection(seat, source, serial);
}


// #pragma mark - the Haiku clipboard as a source


static void haiku_source_send(struct wlr_data_source* source,
	const char* mimeType, int32_t fd);
static void haiku_source_destroy(struct wlr_data_source* source);

static const struct wlr_data_source_impl kHaikuSourceImpl = {
	.send = haiku_source_send,
	.destroy = haiku_source_destroy,
};


static void
haiku_source_send(struct wlr_data_source* source, const char* mimeType,
	int32_t fd)
{
	// an X client pastes: the clipboard's text now
	RengaXwmClipboardSend(fd);
}


static void
haiku_source_destroy(struct wlr_data_source* source)
{
	free(source);
}


void
renga_xwm_clipboard_changed(bool hasText)
{
	struct wlr_seat* seat = renga_xwm_seat();
	if (!hasText) {
		if (seat->selection_source != NULL
			&& seat->selection_source->impl == &kHaikuSourceImpl) {
			wlr_seat_set_selection(seat, NULL, 0);
		}
		return;
	}
	struct wlr_data_source* source = calloc(1, sizeof(*source));
	if (source == NULL)
		return;
	wlr_data_source_init(source, &kHaikuSourceImpl);
	static const char* const kTypes[] = {"text/plain;charset=utf-8",
		"text/plain"};
	for (size_t i = 0; i < sizeof(kTypes) / sizeof(kTypes[0]); i++) {
		char** type = wl_array_add(&source->mime_types, sizeof(*type));
		if (type != NULL)
			*type = strdup(kTypes[i]);
	}
	wlr_seat_set_selection(seat, source, 0);
}
