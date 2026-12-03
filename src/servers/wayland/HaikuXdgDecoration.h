#pragma once
#include "WlGlobal.h"
#include "XdgDecorationUnstableV1.h"


/*	Renga: zxdg_decoration_manager_v1 (xdg-decoration-unstable-v1); it
	takes precedence over the server decoration interface GTK 3 uses
	(HaikuServerDecoration.cpp) on a toplevel with both. A toplevel with a decoration
	object gets Renga's window frame (server_side) when its client asks
	for it, does not ask, or unsets its mode; a request for client_side is
	answered with server_side while Renguin's switch "server_frames" is on
	(the default) and honoured when it is off. A toplevel without a
	decoration object of either protocol has no frame: its client draws
	its own.
*/
class HaikuXdgToplevelDecoration;

//! The toplevel goes away before its decoration object (a client that went).
void HaikuXdgDecorationToplevelGone(HaikuXdgToplevelDecoration *decoration);

class HaikuXdgDecorationManagerGlobal: public WlGlocal {
public:
	static HaikuXdgDecorationManagerGlobal *Create(struct wl_display *display);
	virtual ~HaikuXdgDecorationManagerGlobal() = default;
	void Bind(struct wl_client *wl_client, uint32_t version, uint32_t id) override;
};
