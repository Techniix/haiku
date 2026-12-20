/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef GPU_SURFACE_SERVER_H
#define GPU_SURFACE_SERVER_H


/*!	app_server's half of <add-ons/graphics/GpuSurface.h> (GPU item step 3a,
	docs/design/gpu-stack.md "Presentation"): composited presentation of
	client buffers in a view, on any display.

	A surface belongs to one view of one window and lives in that window's
	ServerWindow: every call arrives on the window's port and runs in its
	thread, so views are only touched where app_server touches them anyway.

	A buffer is a linear B_RGB32 or B_RGBA32 image in a cloneable area of
	the client's own team, cloned read-only (GpuSurfaceBitmap: no copy). A
	present makes it the view's bitmap and invalidates the view; it is on
	screen once the window's update session that drew it ends
	(Window::EndUpdate()). Each present then moves through:

		applied   the view's bitmap, waiting for an update session
		in update drawn in the session running now
		shown     on screen since that session ended

	A present that replaces an applied one gets B_GPU_SURFACE_DISCARDED; a
	shown one replaced by the next shown gets B_GPU_SURFACE_RELEASED, with
	its release sync object point signalled. A buffer still used by a later
	present is not released for an earlier one.

	Scanout (step 3b): when the accelerant has a <add-ons/graphics/
	GpuPresent.h> table (version 2), one surface at a time is shown without
	compositing while it is all that can be seen: one output, the view
	exactly the screen and not covered, the buffer the screen's size, and
	no cursor drawn into the frame buffer. Its presents are then flips
	(still set as the view's bitmap, not drawn): flipping until the
	accelerant's B_GPU_EVENT_FLIP_COMPLETE (forwarded to the window's port
	by the scanout thread), then shown, with B_GPU_SURFACE_FLIPPED. The
	first present, clipping change (Desktop) or cursor change (ServerApp)
	that breaks a condition ends it: the plane is disabled and the view
	drawn again, and presents are composited.
	Per output (step 3c): with several outputs, one surface per head, the
	view covering exactly that output (not a mirror, not mirrored) with
	the output's size; "the screen" above is then that output.
*/


#include <ObjectList.h>
#include <Referenceable.h>
#include <add-ons/graphics/GpuSurface.h>

#include <LinkReceiver.h>

#include "ServerBitmap.h"


class ServerWindow;
class View;


//! A client buffer: its area cloned read-only into app_server.
class GpuSurfaceBitmap : public ServerBitmap {
public:
	static	status_t			Create(team_id team,
									const gpu_buffer_desc& desc,
									GpuSurfaceBitmap** _bitmap);
	virtual						~GpuSurfaceBitmap();

			area_id				Clone() const { return fClone; }
			uint32				Offset() const { return fOffset; }

	// step 3b: the accelerant's id of this buffer, valid while
	// fScanoutGeneration is the scanout's (0: not imported)
			uint32				fScanoutId;
			uint32				fScanoutGeneration;
			bool				fScanoutRefused;

private:
								GpuSurfaceBitmap(const gpu_buffer_desc& desc,
									area_id clone, uint8* base);

			area_id				fClone;
			uint32				fOffset;
};


class ServerGpuSurface;


class GpuSurfaceList {
public:
								GpuSurfaceList(ServerWindow* window);
								~GpuSurfaceList();

	// the window's messages (AS_GPU_SURFACE_*; the reply port is read)
			void				HandleMessage(int32 code,
									BPrivate::LinkReceiver& link);

	// hooks of the window
			void				BeginUpdate();
			void				EndUpdate();
			void				ViewRemoving(View* view);
			void				WindowGone();

	// step 3b: AS_GPU_SURFACE_SCANOUT_EVENT, from the scanout thread
			void				HandleScanoutEvent(
									BPrivate::LinkReceiver& link);
			ServerGpuSurface*	Find(int32 id) const { return _Find(id); }
			ServerWindow*		GetWindow() const { return fWindow; }

			int32				CountSurfaces() const
									{ return fSurfaces.CountItems(); }

private:
			ServerGpuSurface*	_Find(int32 id) const;

			ServerWindow*		fWindow;
			BObjectList<ServerGpuSurface, true> fSurfaces;
			int32				fNextId;
};


class Desktop;

/*!	Step 3b: whether the surface on scanout may stay there, after the
	windows' clipping or the cursor changed; called with all windows locked
	(Desktop::_RebuildClippingForAllWindows(), ServerApp's cursor calls).
*/
void gpu_surface_check_scanout(Desktop* desktop);
bool gpu_surface_scanout_active();


#endif	// GPU_SURFACE_SERVER_H
