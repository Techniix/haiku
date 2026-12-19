/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


/*!	GPU presentation, composited (GPU item step 3a; docs/design/
	gpu-stack.md "Presentation"): <add-ons/graphics/GpuSurface.h> end to
	end on any display, with buffers in areas.

	  gpu_surface.create       a surface for a view; a second one for the
	                           same view is B_BUSY
	  gpu_surface.info         the view's size, a refresh rate, B_RGB32
	  gpu_surface.import_refused  an area of another team (B_NOT_ALLOWED),
	                           an image larger than its area, a driver
	                           descriptor (B_NOT_SUPPORTED until step 3b)
	  gpu_surface.shown        a present gets PRESENTED (composited) and
	                           its colour is on screen in the view
	  gpu_surface.replaced     the next present gets PRESENTED and the first
	                           one RELEASED
	  gpu_surface.mailbox      two presents while the window cannot update:
	                           the first is DISCARDED and RELEASED, the
	                           second PRESENTED; the shown one, of the same
	                           buffer, is not released
	  gpu_surface.damage       a present with a damage rectangle redraws only
	                           it: the corner takes the new colour, the
	                           centre keeps the old one
	  gpu_surface.release_point  the release point of a present is
	                           signalled when it is released
	  gpu_surface.lost         the view removed: LOST, presents then fail
*/


#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <drm/drm_syncobj.h>

#include <Application.h>
#include <Bitmap.h>
#include <Screen.h>
#include <View.h>
#include <Window.h>

#include <add-ons/graphics/GpuSurface.h>


#define SUITE "gpu_surface"

static const uint32 kWidth = 200;
static const uint32 kHeight = 150;
static const uint32 kRed = 0xffff0000;
static const uint32 kBlue = 0xff0000ff;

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


//! A cloneable area filled with \a color (B_RGB32), and its descriptor.
static area_id
make_buffer(uint32 color, gpu_buffer_desc* desc, uint32 protection
	= B_READ_AREA | B_WRITE_AREA | B_CLONEABLE_AREA)
{
	size_t size = (kWidth * kHeight * 4 + B_PAGE_SIZE - 1)
		& ~(B_PAGE_SIZE - 1);
	uint32* bits;
	area_id area = create_area("gpu surface test", (void**)&bits,
		B_ANY_ADDRESS, size, B_NO_LOCK, protection);
	if (area < 0)
		return area;
	for (uint32 i = 0; i < kWidth * kHeight; i++)
		bits[i] = color;
	memset(desc, 0, sizeof(*desc));
	desc->handle_type = B_GPU_BUFFER_AREA;
	desc->handle = area;
	desc->width = kWidth;
	desc->height = kHeight;
	desc->bytes_per_row = kWidth * 4;
	desc->format = B_RGB32;
	return area;
}


//! The next event within \a timeout, or type 0.
static gpu_surface_event
next_event(gpu_surface* surface, bigtime_t timeout = 3000000)
{
	gpu_surface_event event = {};
	event.size = sizeof(event);
	bigtime_t end = system_time() + timeout;
	while (true) {
		if (gpu_surface_next_event(surface, &event) == B_OK)
			return event;
		bigtime_t left = end - system_time();
		if (left <= 0)
			break;
		struct pollfd poller = { gpu_surface_event_fd(surface), POLLIN, 0 };
		poll(&poller, 1, (int)(left / 1000) + 1);
	}
	memset(&event, 0, sizeof(event));
	return event;
}


//! Waits for PRESENTED of \a presentId; the other events go to \a log.
static bool
wait_presented(gpu_surface* surface, uint64 presentId, char* log,
	size_t logSize, gpu_surface_event* _presented = NULL)
{
	while (true) {
		gpu_surface_event event = next_event(surface);
		size_t length = strlen(log);
		snprintf(log + length, logSize - length, "%s%u:%llu/%u",
			length > 0 ? " " : "", event.type,
			(unsigned long long)event.present_id, event.buffer);
		if (event.type == 0)
			return false;
		if (event.type == B_GPU_SURFACE_PRESENTED
			&& event.present_id == presentId) {
			if (_presented != NULL)
				*_presented = event;
			return true;
		}
	}
}


//! The screen's colour at \a where (screen coordinates), 0xffRRGGBB.
static uint32
screen_pixel(BPoint where)
{
	// a moment for the frame to reach the screen buffer read below
	snooze(100000);
	BScreen screen;
	BBitmap* bitmap = NULL;
	if (screen.GetBitmap(&bitmap, false) != B_OK || bitmap == NULL)
		return 0;
	uint32 color = 0;
	int32 x = (int32)where.x;
	int32 y = (int32)where.y;
	if (bitmap->Bounds().Contains(where)) {
		const uint8* row = (const uint8*)bitmap->Bits()
			+ y * bitmap->BytesPerRow();
		color = 0xff000000 | (((const uint32*)row)[x] & 0x00ffffff);
	}
	delete bitmap;
	return color;
}


static gpu_surface_present_params
present_params(uint64 presentId)
{
	gpu_surface_present_params params = {};
	params.size = sizeof(params);
	params.flags = B_GPU_FLIP_VSYNC;
	params.present_id = presentId;
	params.wait_fd = -1;
	params.acquire_syncobj = -1;
	params.release_syncobj = -1;
	return params;
}


//! A new binary sync object as a descriptor, or -1.
static int
make_syncobj(int node)
{
	struct drm_syncobj_create create = {};
	if (ioctl(node, DRM_IOCTL_SYNCOBJ_CREATE, &create) != 0)
		return -1;
	struct drm_syncobj_handle handle = {};
	handle.handle = create.handle;
	int fd = ioctl(node, DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD, &handle) == 0
		? handle.fd : -1;
	struct drm_syncobj_destroy destroy = {};
	destroy.handle = create.handle;
	ioctl(node, DRM_IOCTL_SYNCOBJ_DESTROY, &destroy);
	return fd;
}


//! Whether the binary sync object \a fd signals within a second.
static bool
syncobj_signalled(int node, int fd)
{
	struct drm_syncobj_handle handle = {};
	handle.fd = fd;
	if (ioctl(node, DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE, &handle) != 0)
		return false;
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	struct drm_syncobj_wait wait = {};
	wait.handles = (uint64)(uintptr_t)&handle.handle;
	wait.count_handles = 1;
	wait.timeout_nsec = (int64)now.tv_sec * 1000000000 + now.tv_nsec
		+ 1000000000;
	bool signalled = ioctl(node, DRM_IOCTL_SYNCOBJ_WAIT, &wait) == 0;
	struct drm_syncobj_destroy destroy = {};
	destroy.handle = handle.handle;
	ioctl(node, DRM_IOCTL_SYNCOBJ_DESTROY, &destroy);
	return signalled;
}


int
main()
{
	BApplication app("application/x-vnd.Renga-gpu-surface-test");
	BWindow* window = new BWindow(BRect(100, 100, 100 + kWidth - 1,
		100 + kHeight - 1), "GPU surface", B_TITLED_WINDOW,
		B_NOT_RESIZABLE | B_NOT_ZOOMABLE | B_ASYNCHRONOUS_CONTROLS);
	BView* view = new BView(window->Bounds(), "surface", B_FOLLOW_ALL, 0);
	view->SetViewColor(B_TRANSPARENT_COLOR);
	window->AddChild(view);
	window->Show();
	snooze(300000);

	char detail[512];

	// create
	gpu_surface* surface = NULL;
	status_t created = gpu_surface_create(view, 0, &surface);
	gpu_surface* second = NULL;
	status_t again = created == B_OK
		? gpu_surface_create(view, 0, &second) : B_ERROR;
	snprintf(detail, sizeof(detail), "create %s, a second for the view %s",
		strerror(created), strerror(again));
	result("create", created == B_OK && surface != NULL && again == B_BUSY,
		detail);
	if (created != B_OK) {
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return 1;
	}

	// info
	gpu_surface_info info = {};
	info.size = sizeof(info);
	status_t status = gpu_surface_get_info(surface, &info);
	snprintf(detail, sizeof(detail), "%s: %" B_PRIu32 "x%" B_PRIu32
		", %" B_PRIu32 " mHz, format %#x, flags %#" B_PRIx32,
		strerror(status), info.width, info.height, info.refresh_millihz,
		info.preferred_format, info.flags);
	result("info", status == B_OK && info.width == kWidth
		&& info.height == kHeight && info.refresh_millihz > 0
		&& info.preferred_format == B_RGB32, detail);

	// refused imports
	{
		gpu_buffer_desc desc;
		uint32 buffer;
		status_t other = B_ERROR;
		ssize_t cookie = 0;
		area_info kernelArea;
		if (get_next_area_info(1, &cookie, &kernelArea) == B_OK) {
			make_buffer(0, &desc);
			delete_area(desc.handle);
			desc.handle = kernelArea.area;
			other = gpu_surface_import_buffer(surface, &desc, &buffer);
		}
		area_id area = make_buffer(0, &desc);
		desc.height = kHeight * 4;
		status_t tooLarge = gpu_surface_import_buffer(surface, &desc, &buffer);
		delete_area(area);
		gpu_buffer_desc fdDesc = {};
		fdDesc.handle_type = B_GPU_BUFFER_FD;
		fdDesc.handle = 0;
		fdDesc.width = kWidth;
		fdDesc.height = kHeight;
		fdDesc.format = B_RGB32;
		status_t descriptor = gpu_surface_import_buffer(surface, &fdDesc,
			&buffer);
		snprintf(detail, sizeof(detail), "another team's area %s, larger "
			"than its area %s, a descriptor %s", strerror(other),
			strerror(tooLarge), strerror(descriptor));
		result("import_refused", other == B_NOT_ALLOWED
			&& tooLarge == B_BAD_VALUE && descriptor == B_NOT_SUPPORTED,
			detail);
	}

	// shown
	gpu_buffer_desc redDesc;
	gpu_buffer_desc blueDesc;
	area_id redArea = make_buffer(kRed, &redDesc);
	area_id blueArea = make_buffer(kBlue, &blueDesc);
	uint32 red = 0;
	uint32 blue = 0;
	status_t importRed = gpu_surface_import_buffer(surface, &redDesc, &red);
	status_t importBlue = gpu_surface_import_buffer(surface, &blueDesc,
		&blue);
	BPoint center;
	BPoint corner;
	if (window->Lock()) {
		center = view->ConvertToScreen(BPoint(kWidth / 2, kHeight / 2));
		corner = view->ConvertToScreen(BPoint(3, 3));
		window->Unlock();
	}

	gpu_surface_present_params params = present_params(1);
	status = gpu_surface_present(surface, red, &params);
	char log[512] = "";
	gpu_surface_event presented = {};
	bool shown = status == B_OK
		&& wait_presented(surface, 1, log, sizeof(log), &presented);
	uint32 pixel = screen_pixel(center);
	snprintf(detail, sizeof(detail), "imports %s/%s, present %s, events [%s],"
		" mode %u, pixel %#" B_PRIx32, strerror(importRed),
		strerror(importBlue), strerror(status), log, presented.mode, pixel);
	result("shown", shown && presented.mode == B_GPU_SURFACE_COMPOSITED
		&& presented.time > 0 && pixel == kRed, detail);

	// replaced
	params = present_params(2);
	status = gpu_surface_present(surface, blue, &params);
	log[0] = '\0';
	bool presentedBlue = status == B_OK
		&& wait_presented(surface, 2, log, sizeof(log));
	gpu_surface_event released = next_event(surface, 500000);
	pixel = screen_pixel(center);
	snprintf(detail, sizeof(detail), "events [%s] then %u:%llu/%u, pixel %#"
		B_PRIx32, log, released.type,
		(unsigned long long)released.present_id, released.buffer, pixel);
	result("replaced", presentedBlue
		&& released.type == B_GPU_SURFACE_RELEASED
		&& released.present_id == 1 && released.buffer == red
		&& pixel == kBlue, detail);

	// mailbox: the window's thread cannot update while it is locked here
	bool mailbox = false;
	if (window->Lock()) {
		params = present_params(3);
		status_t first = gpu_surface_present(surface, red, &params);
		params = present_params(4);
		status_t secondPresent = gpu_surface_present(surface, blue, &params);
		window->Unlock();
		log[0] = '\0';
		bool fourth = first == B_OK && secondPresent == B_OK
			&& wait_presented(surface, 4, log, sizeof(log));
		gpu_surface_event extra = next_event(surface, 500000);
		mailbox = fourth && strstr(log, "2:3/") != NULL
			&& strstr(log, "3:3/") != NULL && extra.type == 0;
		snprintf(detail, sizeof(detail), "presents %s/%s, events [%s], then "
			"%u:%llu", strerror(first), strerror(secondPresent), log,
			extra.type, (unsigned long long)extra.present_id);
	}
	result("mailbox", mailbox, detail);

	// damage: red only in the top left corner, over the blue
	{
		gpu_rect damage = { 0, 0, 16, 16 };
		params = present_params(5);
		params.damage = &damage;
		params.damage_count = 1;
		status = gpu_surface_present(surface, red, &params);
		log[0] = '\0';
		bool done = status == B_OK
			&& wait_presented(surface, 5, log, sizeof(log));
		uint32 cornerPixel = screen_pixel(corner);
		uint32 centerPixel = screen_pixel(center);
		snprintf(detail, sizeof(detail), "events [%s], corner %#" B_PRIx32
			", centre %#" B_PRIx32, log, cornerPixel, centerPixel);
		result("damage", done && cornerPixel == kRed
			&& centerPixel == kBlue, detail);
	}

	// release point
	{
		int node = open("/dev/syncobj", O_RDWR | O_CLOEXEC);
		int syncobj = node >= 0 ? make_syncobj(node) : -1;
		params = present_params(6);
		params.release_syncobj = syncobj;
		status = gpu_surface_present(surface, blue, &params);
		log[0] = '\0';
		bool sixth = status == B_OK
			&& wait_presented(surface, 6, log, sizeof(log));
		bool early = syncobj >= 0 && syncobj_signalled(node, syncobj);
		params = present_params(7);
		status_t seventh = gpu_surface_present(surface, red, &params);
		bool done = seventh == B_OK
			&& wait_presented(surface, 7, log, sizeof(log));
		bool signalled = syncobj >= 0 && syncobj_signalled(node, syncobj);
		snprintf(detail, sizeof(detail), "sync object %d, events [%s], "
			"signalled while shown %d, after release %d", syncobj, log,
			early, signalled);
		result("release_point", sixth && done && !early && signalled,
			detail);
		if (syncobj >= 0)
			close(syncobj);
		if (node >= 0)
			close(node);
	}

	// lost: the view goes away
	{
		if (window->Lock()) {
			view->RemoveSelf();
			window->Unlock();
		}
		gpu_surface_event lost;
		do {
			lost = next_event(surface);
		} while (lost.type != 0 && lost.type != B_GPU_SURFACE_LOST);
		params = present_params(8);
		status = gpu_surface_present(surface, red, &params);
		snprintf(detail, sizeof(detail), "event %u (error %s), present then "
			"%s", lost.type, strerror(lost.error), strerror(status));
		result("lost", lost.type == B_GPU_SURFACE_LOST
			&& status == B_ENTRY_NOT_FOUND, detail);
		delete view;
	}

	gpu_surface_delete(surface);
	delete_area(redArea);
	delete_area(blueArea);
	window->Lock();
	window->Quit();

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
