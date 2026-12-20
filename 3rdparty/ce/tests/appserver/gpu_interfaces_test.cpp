/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest test: the GPU item's interfaces (relay M-35 step 1,
	docs/design/gpu-stack.md).

	  gpu_interfaces.add_only     GpuPresent.h version 2 keeps every
	                              version 1 field and hook at its offset
	                              (checked at compile time against a copy of
	                              version 1), and syncobj_module.h keeps the
	                              v1 functions in place
	  gpu_interfaces.c_headers    the headers compile as C
	  gpu_interfaces.surface_create gpu_surface_create() makes a surface
	                              (step 3a; before it, B_NOT_SUPPORTED),
	                              and answers B_BAD_VALUE for bad arguments
*/


#include <stddef.h>
#include <stdio.h>

#include <Application.h>
#include <View.h>
#include <Window.h>

#include <add-ons/graphics/GpuPresent.h>
#include <add-ons/graphics/GpuSurface.h>
#include <drivers/syncobj_module.h>


#define SUITE "gpu_interfaces"

extern "C" int gpu_interfaces_c_sizes(void);

static int sFailures = 0;


static void
result(const char* name, bool pass, const char* detail)
{
	printf("CE-TEST %s.%s %s %s\n", SUITE, name, pass ? "PASS" : "FAIL",
		detail);
	fflush(stdout);
	if (!pass)
		sFailures++;
}


// GpuPresent.h version 1 (ce/main 744fa9b4 to f6b8442e, 6af51a3a), as
// Quasar's accelerant implements it
namespace v1 {

typedef struct {
	int32 buffer; uint32 offset; uint32 value;
} gpu_semaphore;

typedef struct {
	gpu_rect source; gpu_rect destination; uint32 flags; int wait_fd;
	gpu_semaphore acquire; gpu_semaphore release; uint64 user_data;
} gpu_flip_params;

typedef struct {
	uint32 type; uint32 head; uint32 plane; uint64 user_data;
	bigtime_t time; uint64 sequence;
} gpu_present_event;

typedef struct {
	uint32 version;
	status_t (*get_caps)(uint32, gpu_present_caps*);
	status_t (*import_buffer)(const gpu_buffer_desc*, uint32*);
	status_t (*release_buffer)(uint32);
	status_t (*flip)(uint32, uint32, uint32, const gpu_flip_params*);
	status_t (*disable_plane)(uint32, uint32);
	status_t (*request_vblank)(uint32, bool);
	int (*event_fd)(void);
	status_t (*next_event)(gpu_present_event*);
	status_t (*export_scanout)(uint32, gpu_buffer_desc*);
} gpu_present_hooks;

}	// namespace v1


#define SAME_OFFSET(type, field) \
	static_assert(offsetof(::type, field) == offsetof(v1::type, field), \
		#type "::" #field " moved")

SAME_OFFSET(gpu_flip_params, source);
SAME_OFFSET(gpu_flip_params, destination);
SAME_OFFSET(gpu_flip_params, flags);
SAME_OFFSET(gpu_flip_params, wait_fd);
SAME_OFFSET(gpu_flip_params, acquire);
SAME_OFFSET(gpu_flip_params, release);
SAME_OFFSET(gpu_flip_params, user_data);
SAME_OFFSET(gpu_present_event, type);
SAME_OFFSET(gpu_present_event, head);
SAME_OFFSET(gpu_present_event, plane);
SAME_OFFSET(gpu_present_event, user_data);
SAME_OFFSET(gpu_present_event, time);
SAME_OFFSET(gpu_present_event, sequence);
SAME_OFFSET(gpu_present_hooks, version);
SAME_OFFSET(gpu_present_hooks, get_caps);
SAME_OFFSET(gpu_present_hooks, import_buffer);
SAME_OFFSET(gpu_present_hooks, release_buffer);
SAME_OFFSET(gpu_present_hooks, flip);
SAME_OFFSET(gpu_present_hooks, disable_plane);
SAME_OFFSET(gpu_present_hooks, request_vblank);
SAME_OFFSET(gpu_present_hooks, event_fd);
SAME_OFFSET(gpu_present_hooks, next_event);
SAME_OFFSET(gpu_present_hooks, export_scanout);
static_assert(sizeof(gpu_flip_params) >= sizeof(v1::gpu_flip_params), "");
static_assert(sizeof(gpu_present_event) >= sizeof(v1::gpu_present_event),
	"");
// syncobj_module_info: v1's last function stays where it was
static_assert(offsetof(syncobj_module_info, create_sync_file)
	== sizeof(module_info) + 15 * sizeof(void*), "syncobj v1 table moved");
static_assert(offsetof(syncobj_module_info, create_driver_fence)
	== sizeof(module_info) + 16 * sizeof(void*), "");
static_assert(B_GPU_PRESENT_VERSION == 2, "");


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);

	char detail[256];
	snprintf(detail, sizeof(detail), "version %d; flip params %zu bytes "
		"(v1 %zu), event %zu (v1 %zu), hooks %zu (v1 %zu)",
		B_GPU_PRESENT_VERSION, sizeof(gpu_flip_params),
		sizeof(v1::gpu_flip_params), sizeof(gpu_present_event),
		sizeof(v1::gpu_present_event), sizeof(gpu_present_hooks),
		sizeof(v1::gpu_present_hooks));
	result("add_only", true, detail);

	int sizes = gpu_interfaces_c_sizes();
	snprintf(detail, sizeof(detail), "C sizes %d", sizes);
	result("c_headers", sizes > 0, detail);

	BApplication app("application/x-vnd.Renga-gpu-interfaces-test");
	BWindow* window = new BWindow(BRect(50, 50, 249, 199), "GPU surface",
		B_TITLED_WINDOW, 0);
	BView* view = new BView(window->Bounds(), "surface", B_FOLLOW_ALL, 0);
	window->AddChild(view);

	gpu_surface* surface = (gpu_surface*)1;
	status_t created = gpu_surface_create(view, 0, &surface);
	gpu_surface* bad = (gpu_surface*)1;
	status_t badView = gpu_surface_create(NULL, 0, &bad);
	status_t badFlags = gpu_surface_create(view, 1, &bad);
	snprintf(detail, sizeof(detail), "create %s (surface %p); no view %s; "
		"unknown flags %s", strerror(created), surface, strerror(badView),
		strerror(badFlags));
	// step 3a: a surface is made now (gpu_surface_test tests it)
	result("surface_create", created == B_OK && surface != NULL
		&& badView == B_BAD_VALUE && badFlags == B_BAD_VALUE, detail);
	if (created == B_OK)
		gpu_surface_delete(surface);

	window->Lock();
	window->Quit();

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
