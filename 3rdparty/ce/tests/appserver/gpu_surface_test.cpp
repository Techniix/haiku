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

	Scanout (step 3b), with a full-screen window and the cursor hidden. On
	the VGA card (no GpuPresent table):
	  gpu_surface.scanout_absent  no FLIP flag; presents are composited
	With ce-test.py --gpu virtio (virtio-gpu, one output):
	  gpu_surface.scanout_other_team  the driver's import and flip ioctls
	                              are app_server's: another team's open
	                              gets B_NOT_ALLOWED, and its open and close
	                              leave the display working (the checks
	                              after it)
	  gpu_surface.scanout_info    the FLIP flag while nothing covers it
	  gpu_surface.scanout_flip    a present is PRESENTED as FLIPPED (and the
	                              screenshot gpu_scanout_flip is all green:
	                              host check gpu_surface.scanout_shown)
	  gpu_surface.scanout_release the next flip: FLIPPED, the first RELEASED
	  gpu_surface.scanout_covered a window over it: no FLIP flag, presents
	                              composited (screenshot gpu_scanout_covered,
	                              taken before that present, shows the frame
	                              buffer again: host check gpu_surface.
	                              scanout_covered)
	  gpu_surface.scanout_back    the window gone: flipped again
	  gpu_surface.scanout_cursor  the cursor shown (drawn into the frame
	                              buffer on virtio-gpu): composited

	Scanout per output (step 3c), with ce-test.py --displays 2 (virtio-gpu,
	two outputs side by side) and a window covering output 1 exactly:
	  gpu_surface.scanout_head_info     the FLIP flag
	  gpu_surface.scanout_head_flip     a present is FLIPPED, on head 1
	                                    only (screenshots gpu_scanout_head0
	                                    and gpu_scanout_head1: host check
	                                    gpu_surface.scanout_head_shown)
	  gpu_surface.scanout_head_other    a window on output 0: still flipped
	  gpu_surface.scanout_head_covered  a window on output 1: composited
	  gpu_surface.scanout_head_back     that window gone: flipped again
	  gpu_surface.scanout_head_whole    a window over the whole screen (both
	                                    outputs): no FLIP flag, composited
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
#include <ScreenOutputs.h>
#include <View.h>
#include <Window.h>

#include <add-ons/graphics/GpuSurface.h>

#include <virtio_info.h>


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
	= B_READ_AREA | B_WRITE_AREA | B_CLONEABLE_AREA, uint32 width = kWidth,
	uint32 height = kHeight)
{
	size_t size = (width * height * 4 + B_PAGE_SIZE - 1)
		& ~(B_PAGE_SIZE - 1);
	uint32* bits;
	area_id area = create_area("gpu surface test", (void**)&bits,
		B_ANY_ADDRESS, size, B_NO_LOCK, protection);
	if (area < 0)
		return area;
	for (uint32 i = 0; i < width * height; i++)
		bits[i] = color;
	memset(desc, 0, sizeof(*desc));
	desc->handle_type = B_GPU_BUFFER_AREA;
	desc->handle = area;
	desc->width = width;
	desc->height = height;
	desc->bytes_per_row = width * 4;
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


//! Presents \a buffer as \a presentId; the PRESENTED event, or type 0.
static gpu_surface_event
present_and_wait(gpu_surface* surface, uint32 buffer, uint64 presentId,
	char* log, size_t logSize)
{
	gpu_surface_present_params params = present_params(presentId);
	gpu_surface_event presented = {};
	if (gpu_surface_present(surface, buffer, &params) != B_OK) {
		strlcat(log, " present failed", logSize);
		return presented;
	}
	if (!wait_presented(surface, presentId, log, logSize, &presented))
		memset(&presented, 0, sizeof(presented));
	return presented;
}


static const char*
mode_name(uint32 mode)
{
	switch (mode) {
		case B_GPU_SURFACE_FLIPPED:
			return "flipped";
		case B_GPU_SURFACE_OVERLAY:
			return "overlay";
		case B_GPU_SURFACE_COMPOSITED:
			return "composited";
	}
	return "none";
}


static bool
has_flip_flag(gpu_surface* surface)
{
	gpu_surface_info info = {};
	info.size = sizeof(info);
	return gpu_surface_get_info(surface, &info) == B_OK
		&& (info.flags & B_GPU_SURFACE_FLIP) != 0;
}


//! A borderless grey window over \a frame, shown.
static BWindow*
cover_window(BRect frame, window_feel feel)
{
	BWindow* cover = new BWindow(frame, "cover", B_NO_BORDER_WINDOW_LOOK,
		feel, B_NOT_MOVABLE | B_NOT_RESIZABLE | B_ASYNCHRONOUS_CONTROLS);
	BView* grey = new BView(cover->Bounds(), "grey", B_FOLLOW_ALL, 0);
	grey->SetViewColor(128, 128, 128);
	cover->AddChild(grey);
	cover->Show();
	snooze(1000000);
	return cover;
}


/*!	Step 3c: with two outputs, a surface covering output 1 is scanned out
	on head 1 alone; windows on output 0 leave it so, a window on output 1
	does not. \a outputs, \a count: get_screen_outputs().
*/
static void
scanout_head_checks(const screen_output_info* outputs, int32 count)
{
	static const uint32 kGreen = 0xff20c060;
	char detail[512];
	char log[640];

	const screen_output_info* second = NULL;
	for (int32 i = 0; i < count; i++) {
		if (outputs[i].enabled && outputs[i].index == 1
			&& outputs[i].mirror_of == 0xffffffff) {
			second = &outputs[i];
		}
	}
	if (second == NULL) {
		result("scanout_head_info", false, "no output 1 of its own");
		return;
	}
	BRect frame = second->frame;
	uint32 width = frame.IntegerWidth() + 1;
	uint32 height = frame.IntegerHeight() + 1;

	be_app->HideCursor();
	BWindow* window = new BWindow(frame, "GPU scanout head 1",
		B_NO_BORDER_WINDOW_LOOK, B_FLOATING_ALL_WINDOW_FEEL, B_NOT_MOVABLE
			| B_NOT_RESIZABLE | B_NOT_ZOOMABLE | B_ASYNCHRONOUS_CONTROLS);
	BView* view = new BView(window->Bounds(), "scanout", B_FOLLOW_ALL, 0);
	view->SetViewColor(B_TRANSPARENT_COLOR);
	window->AddChild(view);
	window->Show();
	snooze(500000);

	gpu_surface* surface = NULL;
	gpu_buffer_desc desc;
	uint32 green = 0;
	area_id greenArea = make_buffer(kGreen, &desc, B_READ_AREA | B_WRITE_AREA
		| B_CLONEABLE_AREA, width, height);
	status_t status = gpu_surface_create(view, 0, &surface);
	if (status == B_OK)
		status = gpu_surface_import_buffer(surface, &desc, &green);
	if (status != B_OK) {
		snprintf(detail, sizeof(detail), "set up: %s", strerror(status));
		result("scanout_head_info", false, detail);
	} else {
		uint64 presentId = 201;
		bool flag = has_flip_flag(surface);
		snprintf(log, sizeof(log), "output 1 at %d,%d %ux%u, FLIP flag %d",
			(int)frame.left, (int)frame.top, width, height, flag);
		result("scanout_head_info", flag, log);

		detail[0] = '\0';
		gpu_surface_event first = present_and_wait(surface, green,
			presentId++, detail, sizeof(detail));
		snprintf(log, sizeof(log), "present %s (%s)", mode_name(first.mode),
			detail);
		result("scanout_head_flip", first.mode == B_GPU_SURFACE_FLIPPED, log);
		snooze(300000);
		printf("CE-HOST screenshot_head gpu_scanout_head0 0\n");
		fflush(stdout);
		snooze(1500000);
		printf("CE-HOST screenshot_head gpu_scanout_head1 1\n");
		fflush(stdout);
		snooze(1500000);

		// a window on output 0 only
		BWindow* cover = cover_window(BRect(100, 100, 399, 299),
			B_MODAL_ALL_WINDOW_FEEL);
		bool otherFlag = has_flip_flag(surface);
		detail[0] = '\0';
		gpu_surface_event other = present_and_wait(surface, green,
			presentId++, detail, sizeof(detail));
		snprintf(log, sizeof(log), "FLIP flag %d, present %s (%s)",
			otherFlag, mode_name(other.mode), detail);
		result("scanout_head_other", otherFlag
			&& other.mode == B_GPU_SURFACE_FLIPPED, log);
		if (cover->Lock())
			cover->Quit();
		snooze(500000);

		// a window on output 1
		cover = cover_window(BRect(frame.left + 100, 100, frame.left + 399,
			299), B_MODAL_ALL_WINDOW_FEEL);
		bool coveredFlag = has_flip_flag(surface);
		detail[0] = '\0';
		gpu_surface_event covered = present_and_wait(surface, green,
			presentId++, detail, sizeof(detail));
		snprintf(log, sizeof(log), "FLIP flag %d, present %s (%s)",
			coveredFlag, mode_name(covered.mode), detail);
		result("scanout_head_covered", !coveredFlag
			&& covered.mode == B_GPU_SURFACE_COMPOSITED, log);
		if (cover->Lock())
			cover->Quit();
		snooze(500000);

		detail[0] = '\0';
		gpu_surface_event back = present_and_wait(surface, green,
			presentId++, detail, sizeof(detail));
		snprintf(log, sizeof(log), "present %s (%s)", mode_name(back.mode),
			detail);
		result("scanout_head_back", back.mode == B_GPU_SURFACE_FLIPPED, log);

		// the whole screen: no output shows all of it
		if (window->Lock()) {
			BRect whole = BScreen(window).Frame();
			window->MoveTo(whole.LeftTop());
			window->ResizeTo(whole.Width(), whole.Height());
			window->Unlock();
		}
		snooze(1000000);
		bool wholeFlag = has_flip_flag(surface);
		detail[0] = '\0';
		gpu_surface_event whole = present_and_wait(surface, green,
			presentId++, detail, sizeof(detail));
		snprintf(log, sizeof(log), "FLIP flag %d, present %s (%s)",
			wholeFlag, mode_name(whole.mode), detail);
		result("scanout_head_whole", !wholeFlag
			&& whole.mode == B_GPU_SURFACE_COMPOSITED, log);
	}

	if (surface != NULL)
		gpu_surface_delete(surface);
	delete_area(greenArea);
	if (window->Lock())
		window->Quit();
	be_app->ShowCursor();
	snooze(300000);
}


/*!	Step 3b: a full-screen surface is scanned out where the display can
	(virtio-gpu here), and composited again as soon as anything else would
	have to be seen. Colours as in ce-test.py's GPU_SCANOUT_*.
*/
static void
scanout_checks()
{
	static const uint32 kGreen = 0xff20c060;
	static const uint32 kSecondBlue = 0xff3050e0;
	bool virtio = access("/dev/graphics/virtio/0", F_OK) == 0;
	char detail[512];

	screen_output_info outputs[8];
	int32 outputCount = 0;
	if (virtio && BPrivate::get_screen_outputs(outputs, 8, &outputCount)
			== B_OK && outputCount > 1) {
		scanout_head_checks(outputs, outputCount);
		return;
	}

	BRect frame = BScreen().Frame();
	uint32 width = frame.IntegerWidth() + 1;
	uint32 height = frame.IntegerHeight() + 1;
	be_app->HideCursor();
	// floating above every normal window (and Deskbar); the covering
	// window below is modal, above it
	BWindow* window = new BWindow(frame, "GPU scanout",
		B_NO_BORDER_WINDOW_LOOK, B_FLOATING_ALL_WINDOW_FEEL, B_NOT_MOVABLE
			| B_NOT_RESIZABLE | B_NOT_ZOOMABLE | B_ASYNCHRONOUS_CONTROLS);
	BView* view = new BView(window->Bounds(), "scanout", B_FOLLOW_ALL, 0);
	view->SetViewColor(B_TRANSPARENT_COLOR);
	window->AddChild(view);
	window->Show();
	snooze(500000);

	gpu_surface* surface = NULL;
	gpu_buffer_desc desc;
	uint32 green = 0;
	uint32 blue = 0;
	area_id greenArea = make_buffer(kGreen, &desc, B_READ_AREA | B_WRITE_AREA
		| B_CLONEABLE_AREA, width, height);
	status_t status = gpu_surface_create(view, 0, &surface);
	if (status == B_OK)
		status = gpu_surface_import_buffer(surface, &desc, &green);
	area_id blueArea = make_buffer(kSecondBlue, &desc, B_READ_AREA
		| B_WRITE_AREA | B_CLONEABLE_AREA, width, height);
	if (status == B_OK)
		status = gpu_surface_import_buffer(surface, &desc, &blue);
	if (status != B_OK) {
		snprintf(detail, sizeof(detail), "set up: %s", strerror(status));
		result(virtio ? "scanout_flip" : "scanout_absent", false, detail);
	} else if (!virtio) {
		bool flag = has_flip_flag(surface);
		detail[0] = '\0';
		gpu_surface_event presented = present_and_wait(surface, green, 101,
			detail, sizeof(detail));
		char log[640];
		snprintf(log, sizeof(log), "%ux%u, FLIP flag %d, present %s (%s)",
			width, height, flag, mode_name(presented.mode), detail);
		result("scanout_absent", !flag && presented.type
			== B_GPU_SURFACE_PRESENTED
			&& presented.mode == B_GPU_SURFACE_COMPOSITED, log);
	} else {
		char log[640];

		// the driver's scanout ioctls are app_server's only
		int device = open("/dev/graphics/virtio/0", O_RDWR);
		status_t flipStatus = B_ERROR;
		status_t importStatus = B_ERROR;
		if (device >= 0) {
			virtio_gpu_flip_params flip = { 0, 0 };
			flipStatus = ioctl(device, VIRTIO_GPU_FLIP, &flip, sizeof(flip))
				== 0 ? B_OK : errno;
			virtio_gpu_import_buffer_params import = {};
			import.area = greenArea;
			import.width = width;
			import.height = height;
			import.bytes_per_row = width * 4;
			importStatus = ioctl(device, VIRTIO_GPU_IMPORT_BUFFER, &import,
				sizeof(import)) == 0 ? B_OK : errno;
			close(device);
		}
		snprintf(log, sizeof(log), "open %s, flip %s, import %s",
			device >= 0 ? "ok" : strerror(errno), strerror(flipStatus),
			strerror(importStatus));
		result("scanout_other_team", device >= 0
			&& flipStatus == B_NOT_ALLOWED && importStatus == B_NOT_ALLOWED,
			log);
		snooze(300000);

		bool flag = has_flip_flag(surface);
		snprintf(log, sizeof(log), "%ux%u, FLIP flag %d", width, height,
			flag);
		result("scanout_info", flag, log);

		detail[0] = '\0';
		gpu_surface_event first = present_and_wait(surface, green, 101,
			detail, sizeof(detail));
		snprintf(log, sizeof(log), "present %s, sequence %llu (%s)",
			mode_name(first.mode), (unsigned long long)first.sequence,
			detail);
		result("scanout_flip", first.mode == B_GPU_SURFACE_FLIPPED, log);
		snooze(300000);
		printf("CE-HOST screenshot gpu_scanout_flip\n");
		fflush(stdout);
		snooze(1000000);

		// the next flip releases the first buffer
		detail[0] = '\0';
		gpu_surface_event second = present_and_wait(surface, blue, 102,
			detail, sizeof(detail));
		gpu_surface_event event;
		bool released = strstr(detail, "3:101/") != NULL;
		while (!released && (event = next_event(surface, 1000000)).type
				!= 0) {
			released = event.type == B_GPU_SURFACE_RELEASED
				&& event.present_id == 101;
		}
		snprintf(log, sizeof(log), "present %s, first released %d (%s)",
			mode_name(second.mode), released, detail);
		result("scanout_release", second.mode == B_GPU_SURFACE_FLIPPED
			&& released, log);

		// a window over it: the frame buffer is shown again at once
		BWindow* cover = new BWindow(BRect(100, 100, 399, 299), "cover",
			B_NO_BORDER_WINDOW_LOOK, B_MODAL_ALL_WINDOW_FEEL,
			B_NOT_MOVABLE | B_NOT_RESIZABLE | B_ASYNCHRONOUS_CONTROLS);
		BView* grey = new BView(cover->Bounds(), "grey", B_FOLLOW_ALL, 0);
		grey->SetViewColor(128, 128, 128);
		cover->AddChild(grey);
		cover->Show();
		snooze(1000000);
		bool coveredFlag = has_flip_flag(surface);
		printf("CE-HOST screenshot gpu_scanout_covered\n");
		fflush(stdout);
		snooze(1000000);
		detail[0] = '\0';
		gpu_surface_event covered = present_and_wait(surface, green, 103,
			detail, sizeof(detail));
		snprintf(log, sizeof(log), "FLIP flag %d, present %s (%s)",
			coveredFlag, mode_name(covered.mode), detail);
		result("scanout_covered", !coveredFlag
			&& covered.mode == B_GPU_SURFACE_COMPOSITED, log);

		if (cover->Lock())
			cover->Quit();
		snooze(500000);
		detail[0] = '\0';
		gpu_surface_event back = present_and_wait(surface, blue, 104,
			detail, sizeof(detail));
		snprintf(log, sizeof(log), "present %s (%s)", mode_name(back.mode),
			detail);
		result("scanout_back", back.mode == B_GPU_SURFACE_FLIPPED, log);

		be_app->ShowCursor();
		snooze(300000);
		detail[0] = '\0';
		gpu_surface_event cursor = present_and_wait(surface, green, 105,
			detail, sizeof(detail));
		snprintf(log, sizeof(log), "present %s (%s)", mode_name(cursor.mode),
			detail);
		result("scanout_cursor", cursor.mode == B_GPU_SURFACE_COMPOSITED,
			log);
		be_app->HideCursor();
	}

	if (surface != NULL)
		gpu_surface_delete(surface);
	delete_area(greenArea);
	delete_area(blueArea);
	if (window->Lock())
		window->Quit();
	be_app->ShowCursor();
	snooze(300000);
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

	scanout_checks();

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
