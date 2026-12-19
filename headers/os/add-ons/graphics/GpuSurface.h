/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _GPU_SURFACE_H
#define _GPU_SURFACE_H


/*!	Presenting GPU buffers in a view (Renga, roadmap F-47; request R-16 of
	the Quasar NVIDIA driver; docs/design/gpu-stack.md decisions 1, 2 and
	5).

	PROVISIONAL, like <add-ons/graphics/GpuPresent.h>. This is the client
	half of the GPU presentation path: what a Vulkan window system
	integration (Mesa's common WSI, a Renga platform beside Wayland and
	X11, decision 2) calls to show rendered buffers in a BView. app_server
	does the other half with the accelerant's GpuPresent table: it flips a
	buffer onto the screen or an overlay plane when the view can be shown
	that way, and otherwise has the GPU copy it into memory it composites
	(never a CPU copy of GPU memory).

	Until the presentation step of the GPU item lands, libbe has these
	functions but gpu_surface_create() answers B_NOT_SUPPORTED, so a
	program built against this header now runs and falls back (for Quasar,
	to RengaWsi). Every change before the header is final bumps
	B_GPU_SURFACE_VERSION; the structures start with their size, so later
	versions append fields without breaking earlier programs.

	Lifetime and events (decision 1): the client owns its buffers;
	app_server and the driver each hold a reference while they use one.
	Every present gets, in order, B_GPU_SURFACE_PRESENTED (shown, with the
	output, vblank count and time: VK_KHR_present_wait and present_id) or
	B_GPU_SURFACE_DISCARDED (replaced before it was shown), and later
	B_GPU_SURFACE_RELEASED when its buffer may be written again. The same
	release is signalled on release_syncobj's point when one is given
	(decision 4). The event descriptor is readable while events are
	queued, for poll() and epoll.

	Not thread safe per surface: one thread presents and reads events, or
	the caller locks.
*/


#include <add-ons/graphics/GpuPresent.h>


#define B_GPU_SURFACE_VERSION	1


#ifdef __cplusplus
class BView;
#else
typedef struct BView BView;
#endif

typedef struct gpu_surface gpu_surface;


// gpu_surface_info::flags
enum {
	B_GPU_SURFACE_FLIP			= 0x01,	// can be scanned out or put on an
		// overlay plane right now (full screen, or a free plane)
	B_GPU_SURFACE_VRR			= 0x02,	// its output refreshes variably
	B_GPU_SURFACE_SYNCOBJ		= 0x04	// present takes sync object points
};

// gpu_surface_event::type
enum {
	B_GPU_SURFACE_PRESENTED		= 1,
	B_GPU_SURFACE_DISCARDED		= 2,
	B_GPU_SURFACE_RELEASED		= 3,
	B_GPU_SURFACE_RESIZED		= 4,	// the view's size changed: width and
		// height in the event; buffers of the old size are still shown
		// scaled until the next present
	B_GPU_SURFACE_LOST			= 5		// the device was lost or the view
		// went away; error says which. Every buffer is released.
};

// gpu_surface_event::mode: how a present reached the screen
enum {
	B_GPU_SURFACE_FLIPPED		= 1,	// scanned out
	B_GPU_SURFACE_OVERLAY		= 2,	// on an overlay plane
	B_GPU_SURFACE_COMPOSITED	= 3		// copied by the GPU, composited
};


typedef struct {
	uint32		size;				// sizeof(gpu_surface_info)
	uint32		width;				// of the view, in pixels
	uint32		height;
	uint32		output;				// the output (MultiHead.h) it is
									// mostly on
	uint32		refresh_millihz;	// that output's refresh rate
	uint32		flags;				// B_GPU_SURFACE_*
	color_space	preferred_format;	// what flips without conversion
} gpu_surface_info;


typedef struct {
	uint32			size;			// sizeof(gpu_surface_present_params)
	uint32			flags;			// B_GPU_FLIP_VSYNC, _ASYNC, _VRR,
									// _MAILBOX
	uint64			present_id;		// the client's, > 0, increasing;
									// returned in the events
	const gpu_rect*	damage;			// changed rectangles, or NULL: all
	uint32			damage_count;
	int				wait_fd;		// -1, or readable once rendering is
									// complete (a sync_file)
	int				acquire_syncobj;	// -1, or a sync object descriptor:
										// present once acquire_point signalled
	int				release_syncobj;	// -1, or a sync object descriptor:
										// release_point signalled with
										// B_GPU_SURFACE_RELEASED
	uint64			acquire_point;
	uint64			release_point;
} gpu_surface_present_params;


typedef struct {
	uint32		size;				// sizeof(gpu_surface_event)
	uint32		type;				// B_GPU_SURFACE_* events
	uint64		present_id;
	uint32		buffer;				// RELEASED: the buffer
	uint32		mode;				// PRESENTED: B_GPU_SURFACE_FLIPPED ...
	uint32		output;				// PRESENTED: where it was shown
	uint32		width;				// RESIZED
	uint32		height;
	status_t	error;				// LOST
	uint64		sequence;			// PRESENTED: the output's vblank count
	bigtime_t	time;				// PRESENTED: system_time() it was shown
} gpu_surface_event;


#ifdef __cplusplus
extern "C" {
#endif

// A surface for \a view, which must be attached to a window. flags: 0.
status_t	gpu_surface_create(BView* view, uint32 flags,
				gpu_surface** _surface);
void		gpu_surface_delete(gpu_surface* surface);

status_t	gpu_surface_get_info(gpu_surface* surface, gpu_surface_info* info);
	// info->size set by the caller

// \a desc's descriptor is sent to app_server (the caller keeps its own).
status_t	gpu_surface_import_buffer(gpu_surface* surface,
				const gpu_buffer_desc* desc, uint32* _buffer);
status_t	gpu_surface_release_buffer(gpu_surface* surface, uint32 buffer);
	// once app_server and the driver are done with it

status_t	gpu_surface_present(gpu_surface* surface, uint32 buffer,
				const gpu_surface_present_params* params);

int			gpu_surface_event_fd(gpu_surface* surface);
status_t	gpu_surface_next_event(gpu_surface* surface,
				gpu_surface_event* event);
	// event->size set by the caller; B_WOULD_BLOCK when none is queued

#ifdef __cplusplus
}
#endif


#endif	// _GPU_SURFACE_H
