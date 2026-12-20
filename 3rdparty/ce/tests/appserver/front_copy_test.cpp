/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest test: app_server's copies from the back buffer to the screen
	(batch 7, the default display driver; <FrontCopyInfo.h>).

	The same two drawing loads run in each copy mode (plain memcpy, SIMD
	stores, SIMD with changed pixels only), measured with app_server's
	counters (AS_GET_FRONT_COPY_STATS):
	  "same"     a 640x480 view redrawn 60 times with the same pixels
	  "changing" the same view in a new colour each time
	The numbers are QEMU numbers (CE-INFO lines); they show the bytes
	written to the frame buffer, which is what costs on real hardware.

	  front_copy.default_changed   the default mode is "changed"
	  front_copy.same_skipped      "changed" writes at most a tenth of what
	                               the other modes write for "same"
	  front_copy.changing_written  ...and everything for "changing"
	  front_copy.pixels_<mode>     after each load the back buffer has the
	                               view's last colour (read back); the
	                               host checks the screen itself
	                               (front_copy.screen, QEMU's screendump:
	                               the view's colour after every mode, and
	                               no pointer trace in "changed" mode)
	  front_copy.cursor_no_trail   in "changed" mode the software pointer
	                               moved over the view and away leaves no
	                               trace (the shadow mirrors the pointer's
	                               pixels too)
	  front_copy.mode_switch       AS_SET_FRONT_COPY_MODE changes the mode

	Tear-free drawing (M-30, Kasen phase 1): the copies are made once per
	frame of the screen. In a burst, one 64x64 rectangle is filled in a new
	colour 200 times as fast as app_server takes it (each fill a round
	trip); before M-30 every fill was copied to the screen on its own.
	  front_copy.tearfree_default  on by default (stats.pacing)
	  front_copy.tearfree_coalesced  the burst reaches the screen in at most
	                               half as many copies as fills, and in no
	                               more frames than its time allows (plus 4)
	  front_copy.tearfree_last     the last colour is drawn (read back)
	  front_copy.tearfree_latency  a single fill after an idle moment is on
	                               the screen within 50 ms
	  front_copy.tearfree_idle     no frames while nothing is drawn (1 s,
	                               at most 5 for the Deskbar clock)
	  front_copy.tearfree_switch   AS_SET_TEAR_FREE turns it off (each fill
	                               copied at once again) and back on
	  front_copy.tearfree_retrace  on virtio-gpu (--displays 2) the copies
	                               follow the driver's retrace (pacing 2):
	                               it transfers the frame buffer to the host
	                               every 20 ms and releases the retrace
	                               semaphore after each transfer; other
	                               drivers in QEMU have none (timer, noted)
*/


#include <stdarg.h>

#include <algorithm>
#include <stdio.h>
#include <string.h>

#include <AppServerLink.h>
#include <Application.h>
#include <Bitmap.h>
#include <Screen.h>
#include <ServerProtocol.h>
#include <View.h>
#include <Window.h>

#include <FrontCopyInfo.h>
#include <WindowPrivate.h>


#define SUITE "front_copy"

static int sFailures = 0;
static BRect sScreen;


static void
result(const char* name, bool pass, const char* format = "", ...)
{
	char detail[512];
	va_list args;
	va_start(args, format);
	vsnprintf(detail, sizeof(detail), format, args);
	va_end(args);
	printf("CE-TEST %s.%s %s %s\n", SUITE, name, pass ? "PASS" : "FAIL",
		detail);
	fflush(stdout);
	if (!pass)
		sFailures++;
}


static bool
get_stats(front_copy_stats& stats, bool reset)
{
	BPrivate::AppServerLink link;
	link.StartMessage(AS_GET_FRONT_COPY_STATS);
	link.Attach<bool>(reset);
	int32 code;
	if (link.FlushWithReply(code) != B_OK || code != B_OK)
		return false;
	return link.Read(&stats, sizeof(stats)) == B_OK;
}


static bool
set_mode(int32 mode)
{
	BPrivate::AppServerLink link;
	link.StartMessage(AS_SET_FRONT_COPY_MODE);
	link.Attach<int32>(mode);
	int32 code;
	return link.FlushWithReply(code) == B_OK && code == B_OK;
}


static bool
read_pixel(BPoint where, rgb_color& color)
{
	BScreen screen;
	BBitmap* bitmap = NULL;
	BRect frame(where, where);
	if (screen.GetBitmap(&bitmap, false, &frame) != B_OK || bitmap == NULL)
		return false;
	uint8* bits = (uint8*)bitmap->Bits();
	color.blue = bits[0];
	color.green = bits[1];
	color.red = bits[2];
	delete bitmap;
	return true;
}


class FillView : public BView {
public:
	FillView(BRect frame)
		:
		BView(frame, "fill", B_FOLLOW_ALL, B_WILL_DRAW)
	{
		SetViewColor(B_TRANSPARENT_COLOR);
		fColor = make_color(40, 120, 200);
	}

	virtual void Draw(BRect update)
	{
		SetHighColor(fColor);
		FillRect(Bounds());
	}

	rgb_color	fColor;
};


static const char* kModeNames[] = { "plain", "stream", "changed" };


static bool
set_tear_free(bool enabled)
{
	BPrivate::AppServerLink link;
	link.StartMessage(AS_SET_TEAR_FREE);
	link.Attach<bool>(enabled);
	int32 code;
	return link.FlushWithReply(code) == B_OK && code == B_OK;
}


/*!	Fills the same 64x64 rectangle \a count times, each in a new colour and
	each a round trip, as fast as app_server takes them. Returns the time it
	took; \a last is the last colour.
*/
static bigtime_t
fill_burst(BWindow* window, FillView* view, int count, rgb_color& last)
{
	bigtime_t start = system_time();
	for (int i = 0; i < count; i++) {
		if (!window->Lock())
			break;
		last = make_color((i * 7) & 0xff, 255 - ((i * 3) & 0xff),
			(i * 37) & 0xff);
		view->SetHighColor(last);
		view->FillRect(BRect(200, 200, 263, 263));
		view->Sync();
		window->Unlock();
	}
	return system_time() - start;
}


static void
tear_free_checks(BWindow* window, FillView* view)
{
	front_copy_stats stats;
	bool got = get_stats(stats, true);
	result("tearfree_default", got && stats.pacing != B_TEAR_FREE_OFF,
		"pacing %u (0 off, 1 timer, 2 retrace)", got ? stats.pacing : 0);

	const int kFills = 200;
	snooze(300000);
	get_stats(stats, true);
	rgb_color last;
	bigtime_t took = fill_burst(window, view, kFills, last);
	snooze(100000);
	got = get_stats(stats, false);
	// the fastest real refresh rate taken is 240 Hz
	uint64 frameLimit = took / 4166 + 4;
	result("tearfree_coalesced", got && stats.rects * 2 <= (uint64)kFills
		&& stats.frames <= frameLimit,
		"%d fills in %.1f ms: %" B_PRIu64 " rects copied, %u frames (at most %"
		B_PRIu64 ")", kFills, took / 1000.0, got ? stats.rects : 0,
		got ? stats.frames : 0, frameLimit);
	printf("CE-INFO front_copy QEMU: tear-free burst, %d fills in %.1f ms, %"
		B_PRIu64 " rects, %u frames, %.1f ms copying\n", kFills, took / 1000.0,
		stats.rects, stats.frames, stats.copy_time / 1000.0);
	fflush(stdout);

	BPoint where(230, 230);
	if (window->Lock()) {
		where = view->ConvertToScreen(where);
		window->Unlock();
	}
	rgb_color shown;
	bool read = read_pixel(where, shown);
	result("tearfree_last", read && shown.red == last.red
		&& shown.green == last.green && shown.blue == last.blue,
		"%d,%d,%d, expected %d,%d,%d", shown.red, shown.green, shown.blue,
		last.red, last.green, last.blue);

	// one fill after an idle moment
	snooze(500000);
	get_stats(stats, true);
	bigtime_t start = system_time();
	fill_burst(window, view, 1, last);
	bigtime_t shownAfter = -1;
	while (system_time() - start < 500000) {
		if (get_stats(stats, false) && stats.rects > 0) {
			shownAfter = system_time() - start;
			break;
		}
		snooze(1000);
	}
	result("tearfree_latency", shownAfter >= 0 && shownAfter <= 50000,
		"on the screen after %.1f ms", shownAfter / 1000.0);

	snooze(300000);
	get_stats(stats, true);
	snooze(1000000);
	got = get_stats(stats, false);
	result("tearfree_idle", got && stats.frames <= 5, "%u frames in 1 s",
		got ? stats.frames : 0);

	accelerant_device_info device;
	memset(&device, 0, sizeof(device));
	bool virtio = BScreen().GetDeviceInfo(&device) == B_OK
		&& strcmp(device.chipset, "Virtio") == 0;
	get_stats(stats, false);
	if (virtio) {
		result("tearfree_retrace", stats.pacing == B_TEAR_FREE_RETRACE,
			"virtio-gpu: pacing %u (want 2, the driver's retrace)",
			stats.pacing);
	} else {
		result("tearfree_retrace", true, "%s has no retrace semaphore in "
			"QEMU, pacing %u (timer)", device.chipset, stats.pacing);
	}

	bool off = set_tear_free(false);
	got = get_stats(stats, true);
	bool isOff = got && stats.pacing == B_TEAR_FREE_OFF;
	fill_burst(window, view, 50, last);
	snooze(100000);
	get_stats(stats, false);
	uint64 offRects = stats.rects;
	bool on = set_tear_free(true);
	snooze(100000);
	got = get_stats(stats, false);
	result("tearfree_switch", off && isOff && offRects >= 50 && on && got
		&& stats.pacing != B_TEAR_FREE_OFF,
		"off: %s, %" B_PRIu64 " rects for 50 fills; on again: %s, pacing %u",
		off && isOff ? "yes" : "no", offRects, on ? "yes" : "no",
		got ? stats.pacing : 0);
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);
	BApplication app("application/x-vnd.Renga-front-copy-test");
	sScreen = BScreen().Frame();

	front_copy_stats stats;
	bool got = get_stats(stats, true);
	result("default_changed", got && stats.mode == B_FRONT_COPY_CHANGED,
		"mode %d, simd %d, shadow %u bytes", got ? (int)stats.mode : -1,
		got ? (int)stats.simd : -1, got ? stats.shadow_size : 0);

	BWindow* window = new BWindow(BRect(100, 100, 739, 579), "Front copy",
		B_TITLED_WINDOW, B_NOT_RESIZABLE);
	FillView* view = new FillView(window->Bounds());
	window->AddChild(view);
	window->Show();
	snooze(1000000);

	uint64 written[3][2] = {};
	uint64 requested[3][2] = {};
	for (int32 mode = 0; mode < 3; mode++) {
		set_mode(mode);
		snooze(500000);
		for (int load = 0; load < 2; load++) {
			get_stats(stats, true);
			for (int i = 0; i < 60; i++) {
				if (window->Lock()) {
					if (load == 1) {
						view->fColor = make_color(i * 4, 255 - i * 4,
							(i * 37) & 0xff);
					}
					view->Invalidate();
					window->Unlock();
				}
				// let each frame reach the screen before the next
				if (window->Lock()) {
					view->Sync();
					window->Unlock();
				}
				snooze(15000);
			}
			snooze(300000);
			get_stats(stats, false);
			written[mode][load] = stats.bytes_written;
			requested[mode][load] = stats.bytes_requested;
			printf("CE-INFO front_copy QEMU: mode %s, load %s: %" B_PRIu64
				" rects, %.1f MB requested, %.1f MB written, %.1f ms copying"
				"\n", kModeNames[mode], load == 0 ? "same" : "changing",
				stats.rects, stats.bytes_requested / 1048576.0,
				stats.bytes_written / 1048576.0, stats.copy_time / 1000.0);
			fflush(stdout);

			rgb_color shown;
			rgb_color expected = view->fColor;
			bool read = read_pixel(BPoint(420, 340), shown);
			if (load == 1) {
				char name[32];
				snprintf(name, sizeof(name), "pixels_%s", kModeNames[mode]);
				result(name, read && shown.red == expected.red
					&& shown.green == expected.green
					&& shown.blue == expected.blue,
					"%d,%d,%d, expected %d,%d,%d", shown.red, shown.green,
					shown.blue, expected.red, expected.green, expected.blue);
			}
			if (window->Lock()) {
				view->fColor = make_color(40, 120, 200);
				view->Invalidate();
				window->Unlock();
			}
			snooze(300000);
			if (load == 1) {
				// the screen itself (QEMU's screendump), checked by the host
				printf("CE-HOST screenshot front_copy_%s\n", kModeNames[mode]);
				fflush(stdout);
				snooze(300000);
			}
		}
	}

	uint64 others = std::max(written[0][0], written[1][0]);
	result("same_skipped", others > 0 && written[2][0] * 10 <= others,
		"changed wrote %" B_PRIu64 " bytes, plain %" B_PRIu64 ", stream %"
		B_PRIu64, written[2][0], written[0][0], written[1][0]);
	result("changing_written", requested[2][1] > 0
		&& written[2][1] * 10 >= requested[2][1] * 9,
		"changed wrote %" B_PRIu64 " of %" B_PRIu64 " bytes requested",
		written[2][1], requested[2][1]);

	// the software pointer over the view and away again
	set_mode(B_FRONT_COPY_CHANGED);
	snooze(500000);
	int32 width = sScreen.IntegerWidth() + 1;
	int32 height = sScreen.IntegerHeight() + 1;
	for (int i = 0; i < 6; i++) {
		printf("CE-HOST pointer usb %d %d\n",
			(int)((int64)(300 + i * 20) * 32767 / width),
			(int)((int64)(300 + i * 10) * 32767 / height));
		fflush(stdout);
		snooze(150000);
	}
	printf("CE-HOST pointer usb %d %d\n", (int)((int64)900 * 32767 / width),
		(int)((int64)650 * 32767 / height));
	fflush(stdout);
	snooze(600000);
	printf("CE-HOST screenshot front_copy_cursor\n");
	fflush(stdout);
	snooze(300000);
	int traces = 0;
	for (int i = 0; i < 6; i++) {
		for (int dy = 0; dy < 12; dy += 3) {
			for (int dx = 0; dx < 12; dx += 3) {
				rgb_color shown;
				if (read_pixel(BPoint(300 + i * 20 + dx, 300 + i * 10 + dy),
						shown) && !(shown.red == 40 && shown.green == 120
						&& shown.blue == 200))
					traces++;
			}
		}
	}
	result("cursor_no_trail", traces == 0, "%d pixels differ from the view",
		traces);

	// Kasen phase 2: on a composited desktop the compositor paces its own
	// frames and the frame pacer stays off (compositor_test covers it)
	if (is_composited_desktop()) {
		printf("CE-INFO front_copy: composited desktop, the tear-free "
			"checks run without the compositor\n");
		fflush(stdout);
	} else
		tear_free_checks(window, view);

	set_mode(B_FRONT_COPY_STREAM);
	get_stats(stats, false);
	bool switched = stats.mode == B_FRONT_COPY_STREAM;
	set_mode(B_FRONT_COPY_CHANGED);
	get_stats(stats, false);
	result("mode_switch", switched && stats.mode == B_FRONT_COPY_CHANGED);

	window->Lock();
	window->Quit();
	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
