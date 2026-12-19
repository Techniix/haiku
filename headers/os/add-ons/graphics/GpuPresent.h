/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _GPU_PRESENT_H
#define _GPU_PRESENT_H


/*!	GPU buffer presentation through the accelerant (Renga, roadmap F-47;
	request R-1 of the Quasar NVIDIA driver, Techniix/nvidia-haiku,
	docs/RENGA-REQUESTS.md).

	PROVISIONAL. This is the table the Quasar driver proposed, with the
	names and the header's home decided (F-58); app_server does not use it
	yet. The app_server side (GPU buffers in overlay bitmaps, a flip queue,
	direct scanout) comes with the GPU stage (F-47), after the open points
	on real hardware are settled. Until then the layout may change; every
	change bumps B_GPU_PRESENT_VERSION, and an accelerant fills in the
	version it implements, so app_server can refuse a table it does not
	know.

	An accelerant offers the table through get_accelerant_hook():
		gpu_present_hooks* hooks
			= (gpu_present_hooks*)get_accelerant_hook(B_GPU_PRESENT_HOOKS,
				NULL);
	It is called by app_server only (the accelerant's owner).

	Buffers are file descriptors (B_GPU_BUFFER_FD): a driver-specific
	shareable descriptor, an nvidiactl memory descriptor for Quasar or a
	dma-buf descriptor for LinuxKPI DRM drivers. An application hands its
	descriptor to app_server with BPrivate::app_server_send_fd()
	(headers/private/app/ServerFdTransfer.h, SCM_RIGHTS on a local socket
	next to the app_server link), and refers to it in app_server messages
	by the token that returns.

	Events (flip completion, vblank) are queued by the accelerant;
	event_fd() is readable while any are queued, for select(), poll() and
	epoll in app_server's own thread.

	A head is an output as <add-ons/graphics/MultiHead.h> numbers them
	(0 is the classic display); flip queues and vblank events are per head
	(gpu-stack decision 5).

	Version 2 (2026-12-19, docs/design/gpu-stack.md, decisions 1-6 as
	agreed with Quasar on 2026-12-14). Add-only: every version 1 field and
	hook keeps its place; app_server reads the version 2 fields of
	gpu_flip_params and gpu_present_event, and calls the version 2 hooks,
	only when the table's version is 2 or higher, and zero-fills them (-1
	for descriptors) for an accelerant of version 1. Version 2 adds:
	 - sync object timelines for a flip's acquire and release
	   (B_GPU_PRESENT_SYNCOBJ; decision 4): descriptors made with
	   DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD (see <drm/drm_syncobj.h>), so they
	   work across the accelerant's and app_server's own device handles;
	 - release events: B_GPU_EVENT_BUFFER_RELEASED when the display stops
	   reading a buffer, apart from B_GPU_EVENT_FLIP_COMPLETE when the next
	   one is shown (decision 1);
	 - B_GPU_EVENT_DISCARDED for a queued flip replaced before it was
	   shown (mailbox presentation);
	 - copy_buffer(): the GPU copies a buffer into a linear buffer in
	   system memory (B_GPU_BUFFER_AREA), which app_server composites, when
	   a window has to be composited and the buffer can't be read by the
	   CPU (video memory, tiled): never a CPU copy of GPU memory (Quasar's
	   2026-12-14 answer);
	 - B_GPU_EVENT_DEVICE_LOST: the device was reset or lost; every
	   imported buffer and queued flip is gone, and app_server falls back
	   to its frame buffer until the accelerant is set up again.
*/


#include <GraphicsDefs.h>
#include <OS.h>


// get_accelerant_hook() feature code ('RGA', vendor neutral).
#define B_GPU_PRESENT_HOOKS		0x52474100
#define B_GPU_PRESENT_VERSION	2


// gpu_buffer_desc::handle_type
enum {
	B_GPU_BUFFER_FD = 1,	// handle is a file descriptor
	B_GPU_BUFFER_AREA = 2	// version 2: handle is an area_id of the
		// caller's team (linear, system memory; modifier 0); only as
		// copy_buffer()'s target
};

// gpu_present_caps::flags
enum {
	B_GPU_PRESENT_VRR			= 0x01,	// variable refresh rate
	B_GPU_PRESENT_ASYNC_FLIP	= 0x02,	// flips without waiting for vblank
	B_GPU_PRESENT_SCALING		= 0x04,	// planes scale source to destination
		// (implies B_GPU_PRESENT_PLACEMENT)
	B_GPU_PRESENT_PLACEMENT		= 0x08,	// overlay planes can be positioned
		// anywhere on the head at their source size (gpu_flip_params::
		// destination honoured, width and height equal to the source's);
		// for hardware that can place an overlay but not scale it
	B_GPU_PRESENT_SEMAPHORES	= 0x10,	// flips wait on gpu_flip_params::
		// acquire and write release in GPU memory (Quasar R-1 amendment)
	// version 2
	B_GPU_PRESENT_SYNCOBJ		= 0x20,	// flips take sync object timeline
		// points (gpu_flip_params::acquire_syncobj, release_syncobj)
	B_GPU_PRESENT_COPY			= 0x40,	// copy_buffer() works
	B_GPU_PRESENT_RELEASE_EVENTS = 0x80	// B_GPU_EVENT_BUFFER_RELEASED and
		// B_GPU_EVENT_DISCARDED are sent
};

// gpu_flip_params::flags
enum {
	B_GPU_FLIP_VSYNC	= 0x01,
	B_GPU_FLIP_ASYNC	= 0x02,
	B_GPU_FLIP_VRR		= 0x04,
	// version 2
	B_GPU_FLIP_MAILBOX	= 0x08	// replaces a flip still queued for the
		// head and plane (that one gets B_GPU_EVENT_DISCARDED) instead of
		// queueing behind it
};

// gpu_present_event::type
enum {
	B_GPU_EVENT_FLIP_COMPLETE	= 1,
	B_GPU_EVENT_VBLANK			= 2,
	// version 2
	B_GPU_EVENT_BUFFER_RELEASED	= 3,	// gpu_present_event::buffer is no
		// longer read by the display (its replacement's flip completed, or
		// the plane was disabled); user_data is the flip's that showed it
	B_GPU_EVENT_DISCARDED		= 4,	// a queued flip was replaced (mailbox)
		// or dropped before it was shown; user_data is that flip's
	B_GPU_EVENT_COPY_COMPLETE	= 5,	// a copy_buffer() finished; user_data
		// is the copy's, error its result
	B_GPU_EVENT_DEVICE_LOST		= 6		// error says why; every buffer id
		// is gone
};


typedef struct {
	int32		x;
	int32		y;
	uint32		width;
	uint32		height;
} gpu_rect;


// A buffer whose format is B_NO_COLOR_SPACE is plain memory, not an image
// (Quasar's convention, accepted 2026-11-14): width is its size in bytes per
// row, height the number of rows, bytes_per_row 0 means width, and modifier
// must be 0. Such a buffer may be named in a gpu_semaphore (acquire or
// release), for instance one page holding the semaphore words, but it is
// never flipped or scanned out.
typedef struct {
	uint32		handle_type;		// B_GPU_BUFFER_FD
	int			handle;				// driver-specific shareable descriptor
	uint32		width;
	uint32		height;
	uint32		bytes_per_row;		// row pitch in bytes; 0 for a non-linear
										// buffer lets the driver derive it
	color_space	format;
	uint64		modifier;			// driver tiling/layout, 0 = linear
	uint64		offset;				// of the image inside the object
} gpu_buffer_desc;


// A 32-bit value in GPU memory the display engine waits on or writes
// (Quasar R-1 amendment, provisional like the rest of this header).
typedef struct {
	int32		buffer;				// an imported buffer id holding the
									// semaphore, or -1 for none
	uint32		offset;				// byte offset of the 32-bit value,
									// 16-byte aligned
	uint32		value;				// acquire: flip once the word equals it;
									// release: written when this buffer is
									// replaced on screen
} gpu_semaphore;


typedef struct {
	uint32		planes_per_head;	// 1 = primary only
	uint32		flags;				// B_GPU_PRESENT_*
	uint32		max_width;
	uint32		max_height;
} gpu_present_caps;


typedef struct {
	gpu_rect	source;				// buffer pixels
	gpu_rect	destination;		// on screen; ignored for the primary plane
	uint32		flags;				// B_GPU_FLIP_*
	int			wait_fd;			// -1, or a descriptor that becomes
									// readable when rendering is complete
	gpu_semaphore acquire;			// with B_GPU_PRESENT_SEMAPHORES: flip
									// once the GPU wrote the value;
									// buffer -1 for none
	gpu_semaphore release;			// written when the buffer leaves the
									// screen; buffer -1 for none
		// A flip gives one of wait_fd, acquire and (version 2)
		// acquire_syncobj: wait_fd for drivers whose display waits on
		// fences, acquire for drivers that set B_GPU_PRESENT_SEMAPHORES,
		// acquire_syncobj for drivers that set B_GPU_PRESENT_SYNCOBJ.
	uint64		user_data;			// returned in the completion event

	// version 2 (B_GPU_PRESENT_SYNCOBJ)
	int			acquire_syncobj;	// -1, or a sync object descriptor:
									// flip once acquire_point signalled
	int			release_syncobj;	// -1, or a sync object descriptor:
									// release_point is signalled when the
									// display stops reading the buffer
									// (with B_GPU_EVENT_BUFFER_RELEASED)
	uint64		acquire_point;		// 0 = the binary fence
	uint64		release_point;		// 0 = the binary fence
} gpu_flip_params;

// Version 2: a GPU copy (copy_buffer()), into a buffer app_server can read.
typedef struct {
	gpu_rect	source;				// pixels of the source buffer
	int32		x;					// where they go in the target
	int32		y;
	int			wait_fd;			// as in gpu_flip_params
	int			acquire_syncobj;	// -1, or a sync object descriptor: copy
									// once acquire_point signalled
	uint64		acquire_point;
	uint64		user_data;			// returned in B_GPU_EVENT_COPY_COMPLETE
} gpu_copy_params;


typedef struct {
	uint32		type;				// B_GPU_EVENT_*
	uint32		head;
	uint32		plane;
	uint64		user_data;
	bigtime_t	time;				// system_time() of the event
	uint64		sequence;			// vblank count

	// version 2
	uint32		buffer;				// B_GPU_EVENT_BUFFER_RELEASED: its id
	status_t	error;				// B_GPU_EVENT_COPY_COMPLETE,
									// B_GPU_EVENT_DEVICE_LOST
} gpu_present_event;


typedef struct {
	uint32		version;			// B_GPU_PRESENT_VERSION implemented
	status_t	(*get_caps)(uint32 head, gpu_present_caps* caps);
	status_t	(*import_buffer)(const gpu_buffer_desc* desc, uint32* _id);
	status_t	(*release_buffer)(uint32 id);
	status_t	(*flip)(uint32 head, uint32 plane, uint32 id,
					const gpu_flip_params* params);
	status_t	(*disable_plane)(uint32 head, uint32 plane);
	// Vblank events for a head: repeat == true sends a B_GPU_EVENT_VBLANK at
	// every vblank until called again with repeat == false; repeat == false
	// sends one event at the next vblank and stops repeating. A request
	// while one is still outstanding does not queue a second event.
	status_t	(*request_vblank)(uint32 head, bool repeat);
	int			(*event_fd)(void);
	status_t	(*next_event)(gpu_present_event* event);
	// R-2: the current scanout buffer of a head, as a new descriptor.
	status_t	(*export_scanout)(uint32 head, gpu_buffer_desc* desc);

	// version 2
	// The GPU copies source (an imported buffer) into target (an imported
	// B_GPU_BUFFER_AREA buffer, B_RGBA32 or B_RGB32) with format
	// conversion and detiling; B_GPU_EVENT_COPY_COMPLETE follows. Returns
	// once the copy is queued. B_GPU_PRESENT_COPY says it works.
	status_t	(*copy_buffer)(uint32 source, uint32 target,
					const gpu_copy_params* params);
} gpu_present_hooks;


#endif	// _GPU_PRESENT_H
