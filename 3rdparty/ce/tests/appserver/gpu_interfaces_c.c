/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*	Part of gpu_interfaces_test: the GPU interface headers compile as C
	(Mesa's WSI and drivers include them from C). */

#include <add-ons/graphics/GpuPresent.h>
#include <add-ons/graphics/GpuSurface.h>
#include <drivers/syncobj_module.h>


int gpu_interfaces_c_sizes(void);


int
gpu_interfaces_c_sizes(void)
{
	return (int)(sizeof(gpu_present_hooks) + sizeof(gpu_flip_params)
		+ sizeof(gpu_surface_event) + sizeof(syncobj_module_info));
}
