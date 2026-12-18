/*
 * Copyright 2005-2009, Axel Dörfler, axeld@pinc-software.de.
 * Distributed under the terms of the MIT License.
 */
#ifndef VIRTIO_INFO_H
#define VIRTIO_INFO_H


#include <Drivers.h>
#include <Accelerant.h>

#include <edid.h>


#define MAX_SCANOUTS 16


struct virtio_gpu_shared_info {
	struct {
		area_id			mode_list_area;		// area containing display mode list
		uint32			mode_count;
		display_mode	current_mode;
		uint32			bytes_per_row;

		area_id			frame_buffer_area;	// area of frame buffer
		uint8*			frame_buffer;
			// pointer to frame buffer (visible by all apps!)

		edid1_raw		edid_raw;
		bool			has_edid;
		uint32			dpms_capabilities;
	} display_info[MAX_SCANOUTS];

	char			name[32];
	uint32			vram_size;

	sem_id			vblank_sem;
		// Renga (M-30): released after each transfer of the frame buffers to
		// the host, which is what the host shows: copying right after it,
		// app_server's frame pacer never races the next transfer
};

//----------------- ioctl() interface ----------------

// list ioctls
enum {
	VIRTIO_GPU_GET_PRIVATE_DATA = B_DEVICE_OP_CODES_END + 1,
	VIRTIO_GPU_GET_DEVICE_NAME,
	VIRTIO_GPU_SET_DISPLAY_MODE,
	VIRTIO_GPU_GET_ENABLED_SCANOUTS,
	VIRTIO_GPU_SET_SCANOUT_SOURCE,
		// Renga (batch 6, <MultiHead.h> version 2): turn a scanout off, or
		// show another scanout's frame buffer on it (mirroring)
};


#define VIRTIO_GPU_NO_SOURCE	0xffffffff

struct virtio_gpu_set_scanout_source_params {
	uint32 scanout;
	uint32 source;
		// VIRTIO_GPU_NO_SOURCE: off; the scanout itself: its own buffer
};


struct virtio_gpu_set_display_mode_params {
	uint32 scanout;
	display_mode mode;
};


#endif	/* VIRTIO_INFO_H */
