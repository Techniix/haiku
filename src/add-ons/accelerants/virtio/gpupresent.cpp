/*
 * Copyright 2026, Techniix. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


/*!	Renga (GPU item step 3b): <add-ons/graphics/GpuPresent.h> version 2 for
	virtio-gpu, so app_server shows a full-screen GpuSurface buffer without
	a copy (docs/design/gpu-stack.md, "Presentation").

	A buffer is an area of app_server's (B_GPU_BUFFER_AREA, its clone of a
	client buffer). The driver makes it a host resource backed by the
	area's own pages (VIRTIO_GPU_IMPORT_BUFFER), and a flip points the
	scanout at that resource (VIRTIO_GPU_FLIP): the host reads the pages,
	nothing is copied in the guest. Flips are done when the call returns,
	so their events are queued at once: B_GPU_EVENT_FLIP_COMPLETE for the
	flip, B_GPU_EVENT_BUFFER_RELEASED for the buffer it replaced.

	Driver descriptors (B_GPU_BUFFER_FD) have no meaning here: virtio-gpu
	without 3D has no GPU memory. copy_buffer() is a CPU copy, which is
	right for this device only: both buffers are in system memory.
	Vblank events and export_scanout() are not offered.
*/


#include "accelerant.h"
#include "accelerant_protos.h"

#include <errno.h>
#include <fcntl.h>
#include <new>
#include <poll.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <add-ons/graphics/GpuPresent.h>
#include <pthread.h>


namespace {


static const uint32 kMaxBuffers = 64;
static const uint32 kMaxEvents = 64;

struct present_buffer {
	int32		resource;			// 0: a free slot
	uint8*		address;			// app_server's mapping, for copies
	uint32		width;
	uint32		height;
	uint32		bytes_per_row;
};


static pthread_mutex_t sLock = PTHREAD_MUTEX_INITIALIZER;

struct Locker {
	Locker() { pthread_mutex_lock(&sLock); }
	~Locker() { pthread_mutex_unlock(&sLock); }
};
static present_buffer sBuffers[kMaxBuffers];
static uint32 sShown[MAX_SCANOUTS];
	// buffer id + 1 on each head, 0 for the frame buffer
static gpu_present_event sEvents[kMaxEvents];
static uint32 sEventHead;
static uint32 sEventCount;
static int sEventPipe[2] = { -1, -1 };


static present_buffer*
buffer_for(uint32 id)
{
	if (id >= kMaxBuffers || sBuffers[id].resource == 0)
		return NULL;
	return &sBuffers[id];
}


//! With sLock held.
static void
queue_event(uint32 type, uint32 head, uint64 userData, uint32 buffer)
{
	if (sEventCount == kMaxEvents) {
		// the oldest goes: app_server reads them as they come
		sEventHead = (sEventHead + 1) % kMaxEvents;
		sEventCount--;
	} else {
		char byte = 0;
		write(sEventPipe[1], &byte, 1);
	}
	gpu_present_event& event = sEvents[(sEventHead + sEventCount) % kMaxEvents];
	memset(&event, 0, sizeof(event));
	event.type = type;
	event.head = head;
	event.user_data = userData;
	event.time = system_time();
	event.buffer = buffer;
	sEventCount++;
}


static bool
head_valid(uint32 head)
{
	return head < MAX_SCANOUTS && (gInfo->enabled_heads & (1u << head)) != 0;
}


static status_t
wait_fd_readable(int fd)
{
	if (fd < 0)
		return B_OK;
	struct pollfd poller = { fd, POLLIN, 0 };
	while (poll(&poller, 1, 5000) < 0) {
		if (errno != EINTR)
			return errno;
	}
	return B_OK;
}


//! Shows \a id + 1 (0: the frame buffer) on \a head. With sLock held.
static status_t
show(uint32 head, uint32 shownId, uint64 userData, bool complete)
{
	virtio_gpu_flip_params params;
	params.scanout = head;
	params.resource = shownId == 0 ? 0 : sBuffers[shownId - 1].resource;
	if (ioctl(gInfo->device, VIRTIO_GPU_FLIP, &params, sizeof(params)) != 0)
		return errno;

	uint32 previous = sShown[head];
	sShown[head] = shownId;
	if (complete)
		queue_event(B_GPU_EVENT_FLIP_COMPLETE, head, userData, shownId - 1);
	if (previous != 0 && previous != shownId)
		queue_event(B_GPU_EVENT_BUFFER_RELEASED, head, 0, previous - 1);
	return B_OK;
}


// #pragma mark - hooks


static status_t
get_caps(uint32 head, gpu_present_caps* caps)
{
	if (caps == NULL || !head_valid(head))
		return B_BAD_VALUE;
	caps->planes_per_head = 1;
	caps->flags = B_GPU_PRESENT_COPY | B_GPU_PRESENT_RELEASE_EVENTS;
	caps->max_width = 16384;
	caps->max_height = 16384;
	return B_OK;
}


static status_t
import_buffer(const gpu_buffer_desc* desc, uint32* _id)
{
	if (desc == NULL || _id == NULL)
		return B_BAD_VALUE;
	if (desc->handle_type != B_GPU_BUFFER_AREA)
		return B_NOT_SUPPORTED;
	if ((desc->format != B_RGB32 && desc->format != B_RGBA32)
		|| desc->modifier != 0 || desc->offset > UINT32_MAX)
		return B_NOT_SUPPORTED;
	area_info area;
	if (get_area_info(desc->handle, &area) != B_OK)
		return B_BAD_VALUE;

	Locker _;
	uint32 id = 0;
	while (id < kMaxBuffers && sBuffers[id].resource != 0)
		id++;
	if (id == kMaxBuffers)
		return B_NO_MEMORY;

	virtio_gpu_import_buffer_params params;
	params.area = desc->handle;
	params.offset = (uint32)desc->offset;
	params.width = desc->width;
	params.height = desc->height;
	params.bytes_per_row = desc->bytes_per_row;
	params.resource = 0;
	if (ioctl(gInfo->device, VIRTIO_GPU_IMPORT_BUFFER, &params,
			sizeof(params)) != 0) {
		return errno;
	}
	present_buffer& buffer = sBuffers[id];
	buffer.resource = params.resource;
	buffer.address = (uint8*)area.address + desc->offset;
	buffer.width = desc->width;
	buffer.height = desc->height;
	buffer.bytes_per_row = desc->bytes_per_row;
	*_id = id;
	return B_OK;
}


static status_t
release_buffer(uint32 id)
{
	Locker _;
	present_buffer* buffer = buffer_for(id);
	if (buffer == NULL)
		return B_BAD_VALUE;
	for (uint32 head = 0; head < MAX_SCANOUTS; head++) {
		if (sShown[head] == id + 1)
			show(head, 0, 0, false);
	}
	ioctl(gInfo->device, VIRTIO_GPU_RELEASE_BUFFER, &buffer->resource,
		sizeof(int32));
	memset(buffer, 0, sizeof(*buffer));
	return B_OK;
}


static status_t
flip(uint32 head, uint32 plane, uint32 id, const gpu_flip_params* params)
{
	if (!head_valid(head) || plane != 0 || params == NULL)
		return B_BAD_VALUE;
	{
		Locker _;
		present_buffer* buffer = buffer_for(id);
		if (buffer == NULL)
			return B_BAD_VALUE;
		// the primary plane shows the whole buffer
		if (params->source.x != 0 || params->source.y != 0
			|| params->source.width != buffer->width
			|| params->source.height != buffer->height) {
			return B_NOT_SUPPORTED;
		}
	}
	// no sync objects (B_GPU_PRESENT_SYNCOBJ is not offered): only wait_fd
	status_t status = wait_fd_readable(params->wait_fd);
	if (status != B_OK)
		return status;

	Locker _;
	if (buffer_for(id) == NULL)
		return B_BAD_VALUE;
	return show(head, id + 1, params->user_data, true);
}


static status_t
disable_plane(uint32 head, uint32 plane)
{
	if (!head_valid(head) || plane != 0)
		return B_BAD_VALUE;
	Locker _;
	if (sShown[head] == 0)
		return B_OK;
	return show(head, 0, 0, false);
}


static status_t
request_vblank(uint32 head, bool repeat)
{
	return B_NOT_SUPPORTED;
}


static int
event_fd(void)
{
	return sEventPipe[0];
}


static status_t
next_event(gpu_present_event* event)
{
	if (event == NULL)
		return B_BAD_VALUE;
	Locker _;
	if (sEventCount == 0)
		return B_WOULD_BLOCK;
	char byte;
	read(sEventPipe[0], &byte, 1);
	*event = sEvents[sEventHead];
	sEventHead = (sEventHead + 1) % kMaxEvents;
	sEventCount--;
	return B_OK;
}


static status_t
export_scanout(uint32 head, gpu_buffer_desc* desc)
{
	return B_NOT_SUPPORTED;
}


static status_t
copy_buffer(uint32 source, uint32 target, const gpu_copy_params* params)
{
	if (params == NULL)
		return B_BAD_VALUE;
	status_t status = wait_fd_readable(params->wait_fd);
	if (status != B_OK)
		return status;

	Locker _;
	present_buffer* from = buffer_for(source);
	present_buffer* to = buffer_for(target);
	if (from == NULL || to == NULL || params->source.x < 0
		|| params->source.y < 0 || params->x < 0 || params->y < 0)
		return B_BAD_VALUE;
	const gpu_rect& rect = params->source;
	if ((uint64)rect.x + rect.width > from->width
		|| (uint64)rect.y + rect.height > from->height
		|| (uint64)params->x + rect.width > to->width
		|| (uint64)params->y + rect.height > to->height)
		return B_BAD_VALUE;
	for (uint32 row = 0; row < rect.height; row++) {
		memcpy(to->address + (params->y + row) * to->bytes_per_row
				+ params->x * 4,
			from->address + (rect.y + row) * from->bytes_per_row
				+ rect.x * 4,
			rect.width * 4);
	}
	queue_event(B_GPU_EVENT_COPY_COMPLETE, 0, params->user_data, target);
	return B_OK;
}


static gpu_present_hooks sHooks = {
	B_GPU_PRESENT_VERSION,
	get_caps,
	import_buffer,
	release_buffer,
	flip,
	disable_plane,
	request_vblank,
	event_fd,
	next_event,
	export_scanout,
	copy_buffer
};


}	// namespace


/*!	The table for app_server, the accelerant's owner (a clone gets none:
	only one team may point the scanouts elsewhere).
*/
void*
virtio_gpu_present_hooks(void)
{
	if (gInfo == NULL || gInfo->is_clone)
		return NULL;
	if (sEventPipe[0] < 0) {
		if (pipe(sEventPipe) != 0)
			return NULL;
		fcntl(sEventPipe[0], F_SETFL, O_NONBLOCK);
		fcntl(sEventPipe[1], F_SETFL, O_NONBLOCK);
	}
	return &sHooks;
}
