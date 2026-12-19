/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


/*!	The client half of GPU presentation (<add-ons/graphics/GpuSurface.h>).
	Interfaces first (relay M-35, step 1 of the GPU item): until app_server
	presents GPU buffers, a surface cannot be made, so programs built
	against the header fall back to their other path.
*/


#include <add-ons/graphics/GpuSurface.h>

#include <stddef.h>


status_t
gpu_surface_create(BView* view, uint32 flags, gpu_surface** _surface)
{
	if (_surface != NULL)
		*_surface = NULL;
	if (view == NULL || _surface == NULL || flags != 0)
		return B_BAD_VALUE;
	return B_NOT_SUPPORTED;
}


void
gpu_surface_delete(gpu_surface* surface)
{
}


status_t
gpu_surface_get_info(gpu_surface* surface, gpu_surface_info* info)
{
	return B_BAD_VALUE;
}


status_t
gpu_surface_import_buffer(gpu_surface* surface, const gpu_buffer_desc* desc,
	uint32* _buffer)
{
	return B_BAD_VALUE;
}


status_t
gpu_surface_release_buffer(gpu_surface* surface, uint32 buffer)
{
	return B_BAD_VALUE;
}


status_t
gpu_surface_present(gpu_surface* surface, uint32 buffer,
	const gpu_surface_present_params* params)
{
	return B_BAD_VALUE;
}


int
gpu_surface_event_fd(gpu_surface* surface)
{
	return B_BAD_VALUE;
}


status_t
gpu_surface_next_event(gpu_surface* surface, gpu_surface_event* event)
{
	return B_BAD_VALUE;
}
