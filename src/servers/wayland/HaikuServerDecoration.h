/*
 * Renga: the server decoration interface that GTK 3 uses
 * (org_kde_kwin_server_decoration_manager), described in Renga's own MIT
 * protocol file src/libs/wayland/protocols/renga-server-decoration.xml
 * (decision A-10, 2026-11-29). Structure after HaiWay's
 * HaikuServerDecoration (X547, MIT; License.md).
 * Copyright 2026, Renga contributors. Distributed under the terms of the
 * MIT License.
 */
#pragma once
#include "WlGlobal.h"


class HaikuSurface;
class HaikuServerDecoration;

class HaikuServerDecorationManagerGlobal: public WlGlocal {
public:
	static HaikuServerDecorationManagerGlobal *Create(struct wl_display *display);
	virtual ~HaikuServerDecorationManagerGlobal() = default;
	void Bind(struct wl_client *wl_client, uint32_t version, uint32_t id) override;
};

//! The surface goes away before its decoration object.
void HaikuServerDecorationSurfaceGone(HaikuServerDecoration *decoration);

//! The mode in effect changed (xdg-decoration came or went): tell the client.
void HaikuServerDecorationModeChanged(HaikuServerDecoration *decoration);
