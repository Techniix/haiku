/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


/*!	The client half of GPU presentation (<add-ons/graphics/GpuSurface.h>;
	GPU item step 3a, docs/design/gpu-stack.md "Presentation").

	A surface talks to its window's ServerWindow directly: the application
	link gives the window's port once (AS_GPU_SURFACE_WINDOW_PORT), and the
	surface then sends every call there on its own link with its own reply
	port, so a render thread presents without the BWindow's lock. Events
	come back on a SOCK_SEQPACKET socket pair: the surface keeps one end
	(gpu_surface_event_fd()) and app_server got the other through
	app_server_send_fd() (F-58).

	Sync (decision 4): the surface waits for wait_fd and the acquire point
	itself before it sends a present (correct, not yet pipelined with the
	GPU); app_server signals the release point with RELEASED.
*/


#include <add-ons/graphics/GpuSurface.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <drm/drm_syncobj.h>

#include <View.h>
#include <Window.h>

#include <AppMisc.h>
#include <AppServerLink.h>
#include <PortLink.h>
#include <ServerFdTransfer.h>
#include <ServerProtocol.h>
#include <syscalls.h>


struct gpu_surface {
	port_id				reply_port;
	BPrivate::PortLink*	link;
	int32				id;
	int					event_fd;
};


//! Sends the started message and reads the reply's code.
static status_t
flush_with_reply(gpu_surface* surface)
{
	int32 code;
	status_t status = surface->link->FlushWithReply(code);
	if (status != B_OK)
		return status == B_BAD_PORT_ID ? B_ENTRY_NOT_FOUND : status;
	return code;
}


static void
start_message(gpu_surface* surface, int32 code)
{
	surface->link->StartMessage(code);
	surface->link->Attach<port_id>(surface->reply_port);
	surface->link->Attach<int32>(surface->id);
}


//! Waits until \a point of the sync object descriptor \a fd has signalled.
static status_t
wait_syncobj(int fd, uint64 point)
{
	int node = open("/dev/syncobj", O_RDWR | O_CLOEXEC);
	if (node < 0)
		return B_NOT_SUPPORTED;
	struct drm_syncobj_handle handle = {};
	handle.fd = fd;
	status_t status = B_OK;
	if (ioctl(node, DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE, &handle) != 0)
		status = errno;
	else {
		struct drm_syncobj_timeline_wait wait = {};
		wait.handles = (uint64)(uintptr_t)&handle.handle;
		wait.points = (uint64)(uintptr_t)&point;
		wait.timeout_nsec = INT64_MAX;
		wait.count_handles = 1;
		wait.flags = DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT;
		if (ioctl(node, DRM_IOCTL_SYNCOBJ_TIMELINE_WAIT, &wait) != 0)
			status = errno;
		struct drm_syncobj_destroy destroy = {};
		destroy.handle = handle.handle;
		ioctl(node, DRM_IOCTL_SYNCOBJ_DESTROY, &destroy);
	}
	close(node);
	return status;
}


status_t
gpu_surface_create(BView* view, uint32 flags, gpu_surface** _surface)
{
	if (_surface != NULL)
		*_surface = NULL;
	if (view == NULL || _surface == NULL || flags != 0)
		return B_BAD_VALUE;
	BWindow* window = view->Window();
	if (window == NULL)
		return B_BAD_VALUE;

	// the window's port, over the application link
	port_id windowPort;
	{
		BPrivate::AppServerLink link;
		link.StartMessage(AS_GPU_SURFACE_WINDOW_PORT);
		link.Attach<int32>(_get_object_token_(window));
		int32 code;
		if (link.FlushWithReply(code) != B_OK || code != B_OK
			|| link.Read<port_id>(&windowPort) != B_OK) {
			return B_BAD_VALUE;
		}
	}

	gpu_surface* surface = (gpu_surface*)calloc(1, sizeof(gpu_surface));
	if (surface == NULL)
		return B_NO_MEMORY;
	surface->event_fd = -1;
	surface->reply_port = create_port(4, "gpu surface reply");
	surface->link = new(std::nothrow) BPrivate::PortLink(windowPort,
		surface->reply_port);
	int sockets[2] = { -1, -1 };
	status_t status = B_OK;
	if (surface->reply_port < 0 || surface->link == NULL)
		status = B_NO_MEMORY;
	else {
		// libbe does not link libnetwork (ServerFdTransfer.cpp)
		status = _kern_socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sockets);
	}

	int32 socketToken = -1;
	if (status == B_OK)
		status = BPrivate::app_server_send_fd(sockets[1], &socketToken);
	if (sockets[1] >= 0)
		close(sockets[1]);		// app_server has its own now
	if (status == B_OK) {
		surface->event_fd = sockets[0];
		fcntl(surface->event_fd, F_SETFL,
			fcntl(surface->event_fd, F_GETFL) | O_NONBLOCK);
		fcntl(surface->event_fd, F_SETFD, FD_CLOEXEC);

		surface->link->StartMessage(AS_GPU_SURFACE_CREATE);
		surface->link->Attach<port_id>(surface->reply_port);
		surface->link->Attach<int32>(_get_object_token_(view));
		surface->link->Attach<int32>(socketToken);
		surface->link->Attach<uint32>(flags);
		status = flush_with_reply(surface);
		if (status == B_OK && surface->link->Read<int32>(&surface->id) != B_OK)
			status = B_ERROR;
	} else if (sockets[0] >= 0)
		close(sockets[0]);

	if (status != B_OK) {
		if (surface->event_fd >= 0)
			close(surface->event_fd);
		delete surface->link;
		if (surface->reply_port >= 0)
			delete_port(surface->reply_port);
		free(surface);
		return status;
	}
	*_surface = surface;
	return B_OK;
}


void
gpu_surface_delete(gpu_surface* surface)
{
	if (surface == NULL)
		return;
	start_message(surface, AS_GPU_SURFACE_DELETE);
	flush_with_reply(surface);
	close(surface->event_fd);
	delete surface->link;
	delete_port(surface->reply_port);
	free(surface);
}


status_t
gpu_surface_get_info(gpu_surface* surface, gpu_surface_info* info)
{
	if (surface == NULL || info == NULL || info->size == 0)
		return B_BAD_VALUE;
	start_message(surface, AS_GPU_SURFACE_GET_INFO);
	status_t status = flush_with_reply(surface);
	if (status != B_OK)
		return status;
	gpu_surface_info server;
	if (surface->link->Read(&server, sizeof(server)) != B_OK)
		return B_ERROR;
	// as much as the caller's version holds
	size_t size = info->size < sizeof(server) ? info->size : sizeof(server);
	server.size = info->size;
	memcpy(info, &server, size);
	return B_OK;
}


status_t
gpu_surface_import_buffer(gpu_surface* surface, const gpu_buffer_desc* desc,
	uint32* _buffer)
{
	if (surface == NULL || desc == NULL || _buffer == NULL)
		return B_BAD_VALUE;
	start_message(surface, AS_GPU_SURFACE_IMPORT);
	surface->link->Attach(desc, sizeof(gpu_buffer_desc));
	status_t status = flush_with_reply(surface);
	if (status != B_OK)
		return status;
	return surface->link->Read<uint32>(_buffer);
}


status_t
gpu_surface_release_buffer(gpu_surface* surface, uint32 buffer)
{
	if (surface == NULL)
		return B_BAD_VALUE;
	start_message(surface, AS_GPU_SURFACE_RELEASE_BUFFER);
	surface->link->Attach<uint32>(buffer);
	return flush_with_reply(surface);
}


status_t
gpu_surface_present(gpu_surface* surface, uint32 buffer,
	const gpu_surface_present_params* params)
{
	if (surface == NULL || params == NULL
		|| params->size < offsetof(gpu_surface_present_params, release_point)
			+ sizeof(uint64)
		|| params->present_id == 0
		|| (params->damage_count > 0 && params->damage == NULL)
		|| params->damage_count > 64) {
		return B_BAD_VALUE;
	}

	// the rendering is done before app_server reads the buffer
	if (params->wait_fd >= 0) {
		struct pollfd poller = { params->wait_fd, POLLIN, 0 };
		while (poll(&poller, 1, -1) < 0) {
			if (errno != EINTR)
				return errno;
		}
	}
	if (params->acquire_syncobj >= 0) {
		status_t status = wait_syncobj(params->acquire_syncobj,
			params->acquire_point);
		if (status != B_OK)
			return status;
	}
	int32 releaseToken = -1;
	if (params->release_syncobj >= 0) {
		status_t status = BPrivate::app_server_send_fd(
			params->release_syncobj, &releaseToken);
		if (status != B_OK)
			return status;
	}

	start_message(surface, AS_GPU_SURFACE_PRESENT);
	surface->link->Attach<uint32>(buffer);
	surface->link->Attach<uint32>(params->flags);
	surface->link->Attach<uint64>(params->present_id);
	surface->link->Attach<int32>(releaseToken);
	surface->link->Attach<uint64>(params->release_point);
	surface->link->Attach<int32>((int32)params->damage_count);
	for (uint32 i = 0; i < params->damage_count; i++)
		surface->link->Attach(&params->damage[i], sizeof(gpu_rect));
	return flush_with_reply(surface);
}


int
gpu_surface_event_fd(gpu_surface* surface)
{
	if (surface == NULL)
		return B_BAD_VALUE;
	return surface->event_fd;
}


status_t
gpu_surface_next_event(gpu_surface* surface, gpu_surface_event* event)
{
	if (surface == NULL || event == NULL || event->size == 0)
		return B_BAD_VALUE;
	gpu_surface_event received;
	ssize_t bytes = _kern_recv(surface->event_fd, &received,
		sizeof(received), MSG_DONTWAIT);
	if (bytes < 0)
		return bytes == B_WOULD_BLOCK || bytes == EAGAIN ? B_WOULD_BLOCK
			: (status_t)bytes;
	if (bytes == 0) {
		// app_server closed its end: the window is gone
		memset(&received, 0, sizeof(received));
		received.type = B_GPU_SURFACE_LOST;
		received.error = B_ENTRY_NOT_FOUND;
	} else if ((size_t)bytes < sizeof(received))
		return B_ERROR;
	size_t size = event->size < sizeof(received) ? event->size
		: sizeof(received);
	received.size = event->size;
	memcpy(event, &received, size);
	return B_OK;
}
