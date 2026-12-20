/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest test: Kasen phase 2, the composited desktop (RenkuOS's
	compositor family, M-22 item 2). The compositor is off by default; the
	harness turns it on with --composited (~/config/settings/Renga/
	compositor-test, harness images only).

	  compositor.state            is_composited_desktop() is false by
	                              default and true with --composited
	Composited only (otherwise noted as not applicable):
	  compositor.window_pixels    a window's colour is on the screen
	                              (composited from its buffer)
	  compositor.uncover_no_redraw  moving a window off another shows the
	                              lower one's pixels without asking it to
	                              draw again
	  compositor.buffers          each shown window has a "window buffer"
	                              area in app_server, and hiding one frees
	                              its buffer
	  compositor.transparent      a B_TRANSPARENT_WINDOW whose view is
	                              B_TRANSPARENT_COLOR shows the window
	                              behind it
*/


#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <Application.h>
#include <Bitmap.h>
#include <OS.h>
#include <Screen.h>
#include <View.h>
#include <Window.h>

#include <WindowPrivate.h>


#define SUITE "compositor"

static int sFailures = 0;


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


static bool
same(const rgb_color& a, const rgb_color& b)
{
	return a.red == b.red && a.green == b.green && a.blue == b.blue;
}


static team_id
app_server_team()
{
	int32 cookie = 0;
	team_info info;
	while (get_next_team_info(&cookie, &info) == B_OK) {
		if (strstr(info.args, "app_server") != NULL)
			return info.team;
	}
	return -1;
}


static int32
window_buffers(team_id team)
{
	int32 count = 0;
	ssize_t cookie = 0;
	area_info info;
	while (get_next_area_info(team, &cookie, &info) == B_OK) {
		if (strcmp(info.name, "window buffer") == 0)
			count++;
	}
	return count;
}


class ColorView : public BView {
public:
	ColorView(BRect frame, rgb_color color)
		:
		BView(frame, "color", B_FOLLOW_ALL, B_WILL_DRAW),
		fColor(color),
		fDraws(0)
	{
		SetViewColor(B_TRANSPARENT_COLOR);
	}

	virtual void Draw(BRect update)
	{
		atomic_add(&fDraws, 1);
		SetHighColor(fColor);
		FillRect(Bounds());
	}

	rgb_color	fColor;
	int32		fDraws;
};


static BWindow*
color_window(BRect frame, const char* title, rgb_color color,
	ColorView** _view, uint32 flags = 0)
{
	BWindow* window = new BWindow(frame, title, B_TITLED_WINDOW,
		B_NOT_RESIZABLE | B_ASYNCHRONOUS_CONTROLS | flags);
	ColorView* view = new ColorView(window->Bounds(), color);
	window->AddChild(view);
	window->Show();
	if (_view != NULL)
		*_view = view;
	return window;
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);
	BApplication app("application/x-vnd.Renga-compositor-test");

	bool wanted = access("/boot/home/config/settings/Renga/compositor-test",
		F_OK) == 0;
	bool composited = is_composited_desktop();
	result("state", composited == wanted, "composited %s (%s)",
		composited ? "yes" : "no",
		wanted ? "--composited" : "default: off");

	if (!composited) {
		printf("CE-INFO compositor: not composited, the composited checks "
			"run with --composited\n");
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return sFailures == 0 ? 0 : 1;
	}

	team_id server = app_server_team();
	int32 before = window_buffers(server);

	rgb_color blue = make_color(30, 60, 200);
	rgb_color green = make_color(40, 180, 60);
	ColorView* lowerView;
	BWindow* lower = color_window(BRect(100, 100, 499, 399), "Lower", blue,
		&lowerView);
	snooze(1000000);

	rgb_color shown;
	bool read = read_pixel(BPoint(300, 250), shown);
	result("window_pixels", read && same(shown, blue),
		"%d,%d,%d, expected %d,%d,%d", shown.red, shown.green, shown.blue,
		blue.red, blue.green, blue.blue);

	ColorView* upperView;
	BWindow* upper = color_window(BRect(200, 150, 449, 349), "Upper", green,
		&upperView);
	snooze(1000000);
	int32 buffersShown = window_buffers(server);

	int32 drawsBefore = atomic_get(&lowerView->fDraws);
	if (upper->Lock()) {
		upper->MoveTo(600, 450);
		upper->Unlock();
	}
	snooze(1000000);
	int32 drawsAfter = atomic_get(&lowerView->fDraws);
	read = read_pixel(BPoint(300, 250), shown);
	result("uncover_no_redraw", read && same(shown, blue)
			&& drawsAfter == drawsBefore,
		"uncovered pixel %d,%d,%d (want blue); lower window drew %d times "
		"after the move (want 0)", shown.red, shown.green, shown.blue,
		(int)(drawsAfter - drawsBefore));

	if (upper->Lock()) {
		upper->Hide();
		upper->Unlock();
	}
	snooze(1000000);
	int32 buffersHidden = window_buffers(server);
	result("buffers", server >= 0 && buffersShown >= before + 2
			&& buffersHidden < buffersShown,
		"app_server %d: %d window buffers before, %d with two more windows, "
		"%d with one of them hidden", (int)server, (int)before,
		(int)buffersShown, (int)buffersHidden);

	// a see-through window over the lower one
	ColorView* clearView;
	BWindow* clear = new BWindow(BRect(250, 200, 399, 329), "Clear",
		B_TITLED_WINDOW, B_NOT_RESIZABLE | B_TRANSPARENT_WINDOW);
	clearView = new ColorView(clear->Bounds(), make_color(0, 0, 0, 0));
	clear->AddChild(clearView);
	if (clear->Lock()) {
		// nothing drawn: the view stays clear
		clearView->fColor = make_color(0, 0, 0, 0);
		clearView->SetDrawingMode(B_OP_COPY);
		clear->Unlock();
	}
	clear->Show();
	snooze(1000000);
	read = read_pixel(BPoint(320, 270), shown);
	result("transparent", read && same(shown, blue),
		"%d,%d,%d inside the transparent window, expected the blue window "
		"behind it", shown.red, shown.green, shown.blue);

	printf("CE-HOST screenshot compositor_desktop\n");
	fflush(stdout);
	snooze(500000);

	BWindow* windows[] = { clear, upper, lower };
	for (size_t i = 0; i < sizeof(windows) / sizeof(windows[0]); i++) {
		if (windows[i]->Lock())
			windows[i]->Quit();
	}

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
