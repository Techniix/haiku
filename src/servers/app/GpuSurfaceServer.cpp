/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


#include "GpuSurfaceServer.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <drm/drm_syncobj.h>

#include <Autolock.h>
#include <Region.h>
#include <View.h>

#include <LinkSender.h>
#include <ServerProtocol.h>

#include "Desktop.h"
#include "IntRect.h"
#include "Screen.h"
#include "ServerApp.h"
#include "ServerWindow.h"
#include "View.h"
#include "Window.h"


static const int32 kMaxBuffers = 32;		// per surface
static const int32 kMaxDimension = 16384;
static const int32 kMaxDamage = 64;


// #pragma mark - sync objects


static int
sync_node()
{
	static int sNode = -2;
	if (sNode == -2)
		sNode = open("/dev/syncobj", O_RDWR | O_CLOEXEC);
	return sNode;
}


/*!	Signals \a point of the client's sync object descriptor \a fd (0: its
	binary fence), as DRM's TIMELINE_SIGNAL and SIGNAL do.
*/
static void
signal_syncobj(int fd, uint64 point)
{
	int node = sync_node();
	if (fd < 0 || node < 0)
		return;
	struct drm_syncobj_handle handle = {};
	handle.fd = fd;
	if (ioctl(node, DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE, &handle) != 0)
		return;
	if (point == 0) {
		struct drm_syncobj_array array = {};
		array.handles = (uint64)(addr_t)&handle.handle;
		array.count_handles = 1;
		ioctl(node, DRM_IOCTL_SYNCOBJ_SIGNAL, &array);
	} else {
		struct drm_syncobj_timeline_array array = {};
		array.handles = (uint64)(addr_t)&handle.handle;
		array.points = (uint64)(addr_t)&point;
		array.count_handles = 1;
		ioctl(node, DRM_IOCTL_SYNCOBJ_TIMELINE_SIGNAL, &array);
	}
	struct drm_syncobj_destroy destroy = {};
	destroy.handle = handle.handle;
	ioctl(node, DRM_IOCTL_SYNCOBJ_DESTROY, &destroy);
}


// #pragma mark - GpuSurfaceBitmap


GpuSurfaceBitmap::GpuSurfaceBitmap(const gpu_buffer_desc& desc, area_id clone,
		uint8* base)
	:
	ServerBitmap(BRect(0, 0, desc.width - 1, desc.height - 1), desc.format,
		0, desc.bytes_per_row),
	fClone(clone)
{
	fBuffer = base + desc.offset;
	fToken = -1;
}


GpuSurfaceBitmap::~GpuSurfaceBitmap()
{
	// not ServerBitmap's to free (it deletes fBuffer without fMemory)
	fBuffer = NULL;
	delete_area(fClone);
}


/*static*/ status_t
GpuSurfaceBitmap::Create(team_id team, const gpu_buffer_desc& desc,
	GpuSurfaceBitmap** _bitmap)
{
	if (desc.handle_type == B_GPU_BUFFER_FD)
		return B_NOT_SUPPORTED;		// step 3b: through copy_buffer()
	if (desc.handle_type != B_GPU_BUFFER_AREA)
		return B_BAD_VALUE;
	if ((desc.format != B_RGB32 && desc.format != B_RGBA32)
		|| desc.modifier != 0 || desc.width == 0 || desc.height == 0
		|| desc.width > (uint32)kMaxDimension
		|| desc.height > (uint32)kMaxDimension
		|| desc.bytes_per_row < desc.width * 4
		|| (desc.bytes_per_row % 4) != 0 || (desc.offset % 4) != 0) {
		return B_BAD_VALUE;
	}

	// only an area of the client's own team, and the image inside it
	area_info info;
	if (get_area_info(desc.handle, &info) != B_OK)
		return B_BAD_VALUE;
	if (info.team != team)
		return B_NOT_ALLOWED;
	uint64 end = desc.offset + (uint64)desc.bytes_per_row * desc.height;
	if (end > info.size)
		return B_BAD_VALUE;

	void* address;
	area_id clone = clone_area("gpu surface buffer", &address, B_ANY_ADDRESS,
		B_READ_AREA, desc.handle);
	if (clone < 0)
		return clone;
	// the clone is of the same pages; check its size again (the area may
	// have been resized in between)
	area_info cloneInfo;
	if (get_area_info(clone, &cloneInfo) != B_OK || end > cloneInfo.size) {
		delete_area(clone);
		return B_BAD_VALUE;
	}

	GpuSurfaceBitmap* bitmap = new(std::nothrow) GpuSurfaceBitmap(desc,
		clone, (uint8*)address);
	if (bitmap == NULL) {
		delete_area(clone);
		return B_NO_MEMORY;
	}
	*_bitmap = bitmap;
	return B_OK;
}


// #pragma mark - ServerGpuSurface


struct gpu_presentation {
	BReference<GpuSurfaceBitmap> bitmap;
	uint32		buffer;
	uint64		present_id;
	int			release_syncobj;	// -1: none
	uint64		release_point;

	gpu_presentation()
		:
		buffer(0),
		present_id(0),
		release_syncobj(-1),
		release_point(0)
	{
	}

	bool IsValid() const
	{
		return bitmap.IsSet();
	}
};


class ServerGpuSurface {
public:
	struct buffer_entry {
		uint32		id;
		BReference<GpuSurfaceBitmap> bitmap;
	};

								ServerGpuSurface(int32 id, View* view,
									int eventFd);
								~ServerGpuSurface();

			int32				ID() const { return fId; }
			View*				GetView() const { return fView; }
			bool				IsLost() const { return fView == NULL; }

			void				Send(const gpu_surface_event& event);
			void				SendLost(status_t error);

			buffer_entry*		FindBuffer(uint32 id);
			status_t			AddBuffer(GpuSurfaceBitmap* bitmap,
									uint32* _id);
			status_t			RemoveBuffer(uint32 id);

	// a presentation is done with: released, or discarded and released
			void				Retire(gpu_presentation& presentation,
									bool discarded);
			void				RetireAll();
			bool				InUse(uint32 buffer) const;

			int32				fId;
			View*				fView;
			int					fEventFd;
			BObjectList<buffer_entry, true> fBuffers;
			uint32				fNextBuffer;
			gpu_presentation	fApplied;
			gpu_presentation	fInUpdate;
			gpu_presentation	fShown;
			uint64				fSequence;
			bool				fLostSent;
};


ServerGpuSurface::ServerGpuSurface(int32 id, View* view, int eventFd)
	:
	fId(id),
	fView(view),
	fEventFd(eventFd),
	fBuffers(8),
	fNextBuffer(1),
	fSequence(0),
	fLostSent(false)
{
}


ServerGpuSurface::~ServerGpuSurface()
{
	RetireAll();
	if (fEventFd >= 0)
		close(fEventFd);
}


void
ServerGpuSurface::Send(const gpu_surface_event& event)
{
	if (fEventFd < 0)
		return;
	// one event per message; the client reads them as they come. When it
	// stops reading, events are dropped rather than blocking the window.
	if (send(fEventFd, &event, sizeof(event), MSG_DONTWAIT) < 0
		&& errno != EAGAIN && errno != EWOULDBLOCK) {
		close(fEventFd);
		fEventFd = -1;		// the client closed its end
	}
}


void
ServerGpuSurface::SendLost(status_t error)
{
	if (fLostSent)
		return;
	fLostSent = true;
	gpu_surface_event event = {};
	event.size = sizeof(event);
	event.type = B_GPU_SURFACE_LOST;
	event.error = error;
	Send(event);
}


ServerGpuSurface::buffer_entry*
ServerGpuSurface::FindBuffer(uint32 id)
{
	for (int32 i = 0; i < fBuffers.CountItems(); i++) {
		if (fBuffers.ItemAt(i)->id == id)
			return fBuffers.ItemAt(i);
	}
	return NULL;
}


status_t
ServerGpuSurface::AddBuffer(GpuSurfaceBitmap* bitmap, uint32* _id)
{
	if (fBuffers.CountItems() >= kMaxBuffers)
		return B_NO_MEMORY;
	buffer_entry* entry = new(std::nothrow) buffer_entry;
	if (entry == NULL || !fBuffers.AddItem(entry)) {
		delete entry;
		return B_NO_MEMORY;
	}
	entry->id = fNextBuffer++;
	entry->bitmap.SetTo(bitmap, true);
	*_id = entry->id;
	return B_OK;
}


status_t
ServerGpuSurface::RemoveBuffer(uint32 id)
{
	buffer_entry* entry = FindBuffer(id);
	if (entry == NULL)
		return B_ENTRY_NOT_FOUND;
	// presentations and the view keep their own references
	fBuffers.RemoveItem(entry, true);
	return B_OK;
}


bool
ServerGpuSurface::InUse(uint32 buffer) const
{
	return (fApplied.IsValid() && fApplied.buffer == buffer)
		|| (fInUpdate.IsValid() && fInUpdate.buffer == buffer)
		|| (fShown.IsValid() && fShown.buffer == buffer);
}


void
ServerGpuSurface::Retire(gpu_presentation& presentation, bool discarded)
{
	if (!presentation.IsValid())
		return;
	gpu_presentation done = presentation;
	presentation = gpu_presentation();

	gpu_surface_event event = {};
	event.size = sizeof(event);
	event.present_id = done.present_id;
	event.buffer = done.buffer;
	if (discarded) {
		event.type = B_GPU_SURFACE_DISCARDED;
		Send(event);
	}
	if (!InUse(done.buffer)) {
		// a later present of the same buffer keeps it
		event.type = B_GPU_SURFACE_RELEASED;
		Send(event);
	}
	signal_syncobj(done.release_syncobj, done.release_point);
	if (done.release_syncobj >= 0)
		close(done.release_syncobj);
}


void
ServerGpuSurface::RetireAll()
{
	Retire(fApplied, true);
	Retire(fInUpdate, true);
	Retire(fShown, false);
}


// #pragma mark - GpuSurfaceList


GpuSurfaceList::GpuSurfaceList(ServerWindow* window)
	:
	fWindow(window),
	fSurfaces(4),
	fNextId(1)
{
}


GpuSurfaceList::~GpuSurfaceList()
{
	WindowGone();
}


ServerGpuSurface*
GpuSurfaceList::_Find(int32 id) const
{
	for (int32 i = 0; i < fSurfaces.CountItems(); i++) {
		if (fSurfaces.ItemAt(i)->ID() == id)
			return fSurfaces.ItemAt(i);
	}
	return NULL;
}


//! The view stops showing any of \a surface's buffers.
static void
detach_view(ServerGpuSurface* surface, Window* window)
{
	View* view = surface->GetView();
	if (view == NULL || view->ViewBitmap() == NULL)
		return;
	for (int32 i = 0; i < 3; i++) {
		const gpu_presentation& presentation = i == 0 ? surface->fApplied
			: i == 1 ? surface->fInUpdate : surface->fShown;
		if (presentation.IsValid()
			&& view->ViewBitmap() == presentation.bitmap.Get()) {
			view->SetViewBitmap(NULL, IntRect(), IntRect(), 0, 0);
			BRegion region((BRect)view->Bounds());
			window->InvalidateView(view, region);
			return;
		}
	}
}


void
GpuSurfaceList::HandleMessage(int32 code, BPrivate::LinkReceiver& link)
{
	port_id replyPort;
	if (link.Read<port_id>(&replyPort) != B_OK)
		return;
	BPrivate::LinkSender reply(replyPort);
	Window* window = fWindow->Window();

	switch (code) {
		case AS_GPU_SURFACE_CREATE:
		{
			int32 viewToken;
			int32 socketToken;
			uint32 flags;
			link.Read<int32>(&viewToken);
			link.Read<int32>(&socketToken);
			if (link.Read<uint32>(&flags) != B_OK) {
				reply.StartMessage(B_BAD_DATA);
				break;
			}
			// the descriptor first, so that it is never left behind
			int eventFd = fWindow->App()->TakeClientFd(socketToken);
			View* view;
			status_t status = B_OK;
			if (eventFd < 0)
				status = B_BAD_VALUE;
			else if (flags != 0)
				status = B_BAD_VALUE;
			else if (fWindow->App()->ViewTokens().GetToken(viewToken,
					B_HANDLER_TOKEN, (void**)&view) != B_OK
				|| view->Window() != window) {
				status = B_BAD_VALUE;
			} else {
				// one surface per view
				for (int32 i = 0; i < fSurfaces.CountItems(); i++) {
					if (fSurfaces.ItemAt(i)->GetView() == view)
						status = B_BUSY;
				}
			}
			ServerGpuSurface* surface = NULL;
			if (status == B_OK) {
				fcntl(eventFd, F_SETFL, fcntl(eventFd, F_GETFL) | O_NONBLOCK);
				fcntl(eventFd, F_SETFD, FD_CLOEXEC);
				surface = new(std::nothrow) ServerGpuSurface(fNextId, view,
					eventFd);
				if (surface == NULL || !fSurfaces.AddItem(surface)) {
					delete surface;
					surface = NULL;
					status = B_NO_MEMORY;
				} else {
					eventFd = -1;		// the surface's now
					fNextId++;
				}
			}
			if (eventFd >= 0)
				close(eventFd);
			reply.StartMessage(status);
			if (surface != NULL)
				reply.Attach<int32>(surface->ID());
			break;
		}

		case AS_GPU_SURFACE_DELETE:
		{
			int32 id;
			link.Read<int32>(&id);
			ServerGpuSurface* surface = _Find(id);
			if (surface == NULL) {
				reply.StartMessage(B_ENTRY_NOT_FOUND);
				break;
			}
			detach_view(surface, window);
			fSurfaces.RemoveItem(surface, true);
				// its presentations are released, its socket closed
			reply.StartMessage(B_OK);
			break;
		}

		case AS_GPU_SURFACE_GET_INFO:
		{
			int32 id;
			link.Read<int32>(&id);
			ServerGpuSurface* surface = _Find(id);
			if (surface == NULL || surface->IsLost()) {
				reply.StartMessage(B_ENTRY_NOT_FOUND);
				break;
			}
			gpu_surface_info info = {};
			info.size = sizeof(info);
			IntRect bounds = surface->GetView()->Bounds();
			info.width = bounds.IntegerWidth() + 1;
			info.height = bounds.IntegerHeight() + 1;
			const ::Screen* screen = window->Screen();
			if (screen != NULL) {
				info.output = screen->ID();
				display_mode mode;
				screen->GetMode(mode);
				uint64 total = (uint64)mode.timing.h_total
					* mode.timing.v_total;
				if (total > 0) {
					info.refresh_millihz = (uint32)((uint64)
						mode.timing.pixel_clock * 1000000 / total);
				}
			}
			info.flags = sync_node() >= 0 ? B_GPU_SURFACE_SYNCOBJ : 0;
			info.preferred_format = B_RGB32;
			reply.StartMessage(B_OK);
			reply.Attach(&info, sizeof(info));
			break;
		}

		case AS_GPU_SURFACE_IMPORT:
		{
			int32 id;
			gpu_buffer_desc desc;
			link.Read<int32>(&id);
			if (link.Read(&desc, sizeof(desc)) != B_OK) {
				reply.StartMessage(B_BAD_DATA);
				break;
			}
			ServerGpuSurface* surface = _Find(id);
			if (surface == NULL || surface->IsLost()) {
				reply.StartMessage(B_ENTRY_NOT_FOUND);
				break;
			}
			GpuSurfaceBitmap* bitmap;
			status_t status = GpuSurfaceBitmap::Create(
				fWindow->App()->ClientTeam(), desc, &bitmap);
			uint32 buffer = 0;
			if (status == B_OK) {
				status = surface->AddBuffer(bitmap, &buffer);
				if (status != B_OK)
					bitmap->ReleaseReference();
			}
			reply.StartMessage(status);
			if (status == B_OK)
				reply.Attach<uint32>(buffer);
			break;
		}

		case AS_GPU_SURFACE_RELEASE_BUFFER:
		{
			int32 id;
			uint32 buffer;
			link.Read<int32>(&id);
			link.Read<uint32>(&buffer);
			ServerGpuSurface* surface = _Find(id);
			reply.StartMessage(surface == NULL ? B_ENTRY_NOT_FOUND
				: surface->RemoveBuffer(buffer));
			break;
		}

		case AS_GPU_SURFACE_PRESENT:
		{
			int32 id;
			uint32 buffer;
			uint32 flags;
			uint64 presentId;
			int32 syncobjToken;
			uint64 releasePoint;
			int32 damageCount;
			link.Read<int32>(&id);
			link.Read<uint32>(&buffer);
			link.Read<uint32>(&flags);
			link.Read<uint64>(&presentId);
			link.Read<int32>(&syncobjToken);
			link.Read<uint64>(&releasePoint);
			status_t status = link.Read<int32>(&damageCount);
			gpu_rect damage[kMaxDamage];
			if (status == B_OK && (damageCount < 0
					|| damageCount > kMaxDamage)) {
				status = B_BAD_VALUE;
			}
			for (int32 i = 0; status == B_OK && i < damageCount; i++)
				status = link.Read(&damage[i], sizeof(gpu_rect));
			int releaseFd = syncobjToken >= 0
				? fWindow->App()->TakeClientFd(syncobjToken) : -1;
			if (status == B_OK && syncobjToken >= 0 && releaseFd < 0)
				status = B_BAD_VALUE;

			ServerGpuSurface* surface = _Find(id);
			ServerGpuSurface::buffer_entry* entry = NULL;
			if (status != B_OK)
				;
			else if (surface == NULL || surface->IsLost())
				status = B_ENTRY_NOT_FOUND;
			else if ((entry = surface->FindBuffer(buffer)) == NULL)
				status = B_BAD_VALUE;
			else if (presentId == 0)
				status = B_BAD_VALUE;
			if (status != B_OK) {
				if (releaseFd >= 0)
					close(releaseFd);
				reply.StartMessage(status);
				break;
			}

			gpu_presentation presentation;
			presentation.bitmap = entry->bitmap;
			presentation.buffer = buffer;
			presentation.present_id = presentId;
			presentation.release_syncobj = releaseFd;
			presentation.release_point = releasePoint;

			// a present not drawn yet is replaced (mailbox; FIFO
			// presentation waits for PRESENTED before the next one)
			gpu_presentation replaced = surface->fApplied;
			surface->fApplied = presentation;
			surface->Retire(replaced, true);

			View* view = surface->GetView();
			GpuSurfaceBitmap* bitmap = entry->bitmap.Get();
			IntRect bounds = view->Bounds();
			IntRect source(0, 0, bitmap->Width() - 1, bitmap->Height() - 1);
			view->SetViewBitmap(bitmap, source, bounds, B_FOLLOW_ALL_SIDES,
				0);

			// damage: only with the buffer at the view's size, where it
			// maps 1:1 (the rest is as in the previous present)
			BRegion region;
			if (damageCount > 0 && bounds.IntegerWidth() + 1
					== bitmap->Width()
				&& bounds.IntegerHeight() + 1 == bitmap->Height()) {
				for (int32 i = 0; i < damageCount; i++) {
					if (damage[i].width == 0 || damage[i].height == 0)
						continue;
					region.Include(BRect(bounds.left + damage[i].x,
						bounds.top + damage[i].y,
						bounds.left + damage[i].x + damage[i].width - 1,
						bounds.top + damage[i].y + damage[i].height - 1));
				}
				BRegion clip((BRect)bounds);
				region.IntersectWith(&clip);
			} else
				region.Set((BRect)bounds);
			if (region.CountRects() > 0)
				window->InvalidateView(view, region);
			reply.StartMessage(B_OK);
			break;
		}

		default:
			reply.StartMessage(B_BAD_VALUE);
			break;
	}
	// the client names the reply port: a full one never holds up the
	// window's thread for long
	reply.Flush(1000000);
}


void
GpuSurfaceList::BeginUpdate()
{
	for (int32 i = 0; i < fSurfaces.CountItems(); i++) {
		ServerGpuSurface* surface = fSurfaces.ItemAt(i);
		if (!surface->fApplied.IsValid())
			continue;
		// drawn in this session (the invalidation was before it began)
		gpu_presentation replaced = surface->fInUpdate;
		surface->fInUpdate = surface->fApplied;
		surface->fApplied = gpu_presentation();
		surface->Retire(replaced, true);
	}
}


void
GpuSurfaceList::EndUpdate()
{
	bigtime_t now = system_time();
	const ::Screen* screen = fWindow->Window()->Screen();
	for (int32 i = 0; i < fSurfaces.CountItems(); i++) {
		ServerGpuSurface* surface = fSurfaces.ItemAt(i);
		if (!surface->fInUpdate.IsValid())
			continue;
		gpu_presentation previous = surface->fShown;
		surface->fShown = surface->fInUpdate;
		surface->fInUpdate = gpu_presentation();

		gpu_surface_event event = {};
		event.size = sizeof(event);
		event.type = B_GPU_SURFACE_PRESENTED;
		event.present_id = surface->fShown.present_id;
		event.buffer = surface->fShown.buffer;
		event.mode = B_GPU_SURFACE_COMPOSITED;
		event.output = screen != NULL ? screen->ID() : 0;
		event.sequence = ++surface->fSequence;
		event.time = now;
		surface->Send(event);
		surface->Retire(previous, false);
	}
}


void
GpuSurfaceList::ViewRemoving(View* view)
{
	for (int32 i = 0; i < fSurfaces.CountItems(); i++) {
		ServerGpuSurface* surface = fSurfaces.ItemAt(i);
		View* own = surface->GetView();
		bool below = false;
		for (View* v = own; v != NULL; v = v->Parent()) {
			if (v == view) {
				below = true;
				break;
			}
		}
		if (!below)
			continue;
		// the view goes: every buffer released, the surface stays until
		// the client deletes it
		surface->RetireAll();
		surface->SendLost(B_ENTRY_NOT_FOUND);
		surface->fView = NULL;
	}
}


void
GpuSurfaceList::WindowGone()
{
	while (ServerGpuSurface* surface = fSurfaces.RemoveItemAt(0)) {
		surface->RetireAll();
		surface->SendLost(B_ENTRY_NOT_FOUND);
		delete surface;
	}
}
