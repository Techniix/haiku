/*
 * Renga: the server decoration interface that GTK 3 uses
 * (org_kde_kwin_server_decoration_manager, version 1), from Renga's own
 * MIT description of it (renga-server-decoration.xml, decision A-10,
 * 2026-11-29). Structure after HaiWay's HaikuServerDecoration (X547, MIT;
 * License.md).
 * Copyright 2026, Renga contributors. Distributed under the terms of the
 * MIT License.
 *
 * Behaviour (the same as before A-9 for clients that ask; see
 * 3rdparty/ce/PORTING.md):
 * - binding the manager sends default_mode Server: Renga draws frames;
 * - a new decoration object puts the surface in Server mode and sends
 *   mode Server; request_mode Server, Client or None is applied and
 *   answered with a mode event carrying that mode; None, like Client,
 *   gives no frame (as before A-9); other values are ignored;
 * - Renguin's "server_frames" switch affects xdg-decoration only: Client
 *   is honoured here also while it is on:
 *   GTK 3 asks for Client for windows with a header bar, which it draws
 *   itself, and does not listen for the mode event, so forcing Server
 *   would give those windows two title bars;
 * - xdg-decoration on the same toplevel takes precedence; the mode event
 *   then reports the xdg-decoration mode;
 * - release (or the client going away) leaves the surface without a
 *   decoration object: no frame, as for a client without either protocol.
 */
#include "HaikuServerDecoration.h"
#include "HaikuCompositor.h"
#include "RengaServerDecoration.h"

#include <AutoDeleter.h>

#include <new>

extern const struct wl_interface org_kde_kwin_server_decoration_manager_interface;


enum {
	SERVER_DECORATION_VERSION = 1,
};


class HaikuServerDecoration: public OrgKdeKwinServerDecoration {
private:
	friend void HaikuServerDecorationSurfaceGone(HaikuServerDecoration*);
	HaikuSurface *fSurface;
	uint32_t fMode = modeServer;
		// the mode the client asked for (Server until it asks)

public:
	HaikuServerDecoration(HaikuSurface *surface): fSurface(surface) {}
	virtual ~HaikuServerDecoration();

	void Apply(uint32_t mode);
	void SendEffectiveMode();
	void HandleRequestMode(uint32_t mode) final;
};


class HaikuServerDecorationManager: public OrgKdeKwinServerDecorationManager {
protected:
	virtual ~HaikuServerDecorationManager() = default;

public:
	void HandleCreate(uint32_t id, struct wl_resource *surface) final;
};


HaikuServerDecorationManagerGlobal *HaikuServerDecorationManagerGlobal::Create(struct wl_display *display)
{
	ObjectDeleter<HaikuServerDecorationManagerGlobal> global(new(std::nothrow) HaikuServerDecorationManagerGlobal());
	if (!global.IsSet()) return NULL;
	if (!global->Init(display, &org_kde_kwin_server_decoration_manager_interface, SERVER_DECORATION_VERSION)) return NULL;
	return global.Detach();
}

void HaikuServerDecorationManagerGlobal::Bind(struct wl_client *wl_client, uint32_t version, uint32_t id)
{
	HaikuServerDecorationManager *manager = new(std::nothrow) HaikuServerDecorationManager();
	if (manager == NULL) {
		wl_client_post_no_memory(wl_client);
		return;
	}
	if (!manager->Init(wl_client, version, id))
		return;
	manager->SendDefaultMode(OrgKdeKwinServerDecorationManager::modeServer);
}


void HaikuServerDecorationManager::HandleCreate(uint32_t id, struct wl_resource *surfaceResource)
{
	HaikuSurface *surface = HaikuSurface::FromResource(surfaceResource);
	if (surface == NULL)
		return;
	HaikuServerDecoration *decoration = new(std::nothrow) HaikuServerDecoration(surface);
	if (decoration == NULL) {
		wl_client_post_no_memory(Client());
		return;
	}
	if (!decoration->Init(Client(), Version(), id))
		return;
	// A second object for the same surface replaces the first.
	if (surface->fServerDecoration != NULL)
		HaikuServerDecorationSurfaceGone(surface->fServerDecoration);
	surface->fServerDecoration = decoration;
	decoration->Apply(OrgKdeKwinServerDecoration::modeServer);
}


void HaikuServerDecorationSurfaceGone(HaikuServerDecoration *decoration)
{
	if (decoration != NULL)
		decoration->fSurface = NULL;
}

void HaikuServerDecorationModeChanged(HaikuServerDecoration *decoration)
{
	if (decoration != NULL)
		decoration->SendEffectiveMode();
}


HaikuServerDecoration::~HaikuServerDecoration()
{
	if (fSurface != NULL && fSurface->fServerDecoration == this) {
		fSurface->fServerDecoration = NULL;
		fSurface->SetServerDecorationMode(HaikuSurface::decorationNone);
	}
}

void HaikuServerDecoration::Apply(uint32_t mode)
{
	if (fSurface == NULL)
		return;
	fMode = mode;
	// None (no decoration at all) and Client both mean no Renga frame
	fSurface->SetServerDecorationMode(mode == modeServer
		? HaikuSurface::decorationServer : HaikuSurface::decorationClient);
	SendEffectiveMode();
}

void HaikuServerDecoration::SendEffectiveMode()
{
	if (fSurface == NULL)
		return;
	// xdg-decoration on the same toplevel decides; otherwise the mode
	// in effect is the one the client asked for
	if (fSurface->XdgDecorationMode() != HaikuSurface::decorationNone)
		SendMode(fSurface->WantsServerFrame() ? modeServer : modeClient);
	else
		SendMode(fMode);
}

void HaikuServerDecoration::HandleRequestMode(uint32_t mode)
{
	// The interface defines no error for an unknown mode: ignore it.
	if (mode > modeServer)
		return;
	Apply(mode);
}
