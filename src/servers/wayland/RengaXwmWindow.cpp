/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	Batch 18 R12b: X windows as Renga windows. The X window manager
	(xwm/, ported from wlroots) tells which X windows are on screen; each
	gets a BWindow with the window's Xwayland surface in it:

	- normal windows: Renga's frame (the yellow tab) with the window's
	  title (_NET_WM_NAME, else WM_NAME), moved and resized by the user;
	  each move or resize is configured back to the X window, so X root
	  coordinates stay screen coordinates (a menu opens where its parent
	  says);
	- windows without decorations (Motif hints, docks, splash screens):
	  no frame;
	- override-redirect windows (menus, tooltips): no frame, at the place
	  the client sets but kept on the screen, floating only over the
	  compositor's own windows (B_FLOATING_APP_WINDOW_FEEL: hidden while a
	  native program is active, so they cannot cover native windows;
	  review of #134), never focused (X keeps the keyboard with the
	  parent and grabs it there);
	- transients (WM_TRANSIENT_FOR): float above their parent, modal ones
	  block it;
	- the close button sends WM_DELETE_WINDOW (or kills the client when
	  it has none, as wlroots does); activating a window focuses its X
	  window (WM_TAKE_FOCUS, _NET_ACTIVE_WINDOW) and raises it;
	- fullscreen, maximise and minimise asked by the client are done with
	  the Renga window and confirmed in _NET_WM_STATE;
	- HiDPI: X coordinates are logical pixels, like a Wayland client's:
	  Renga's display scale for Xwayland's client (HaikuClientScale(),
	  the Renguin display scale or the font size) enlarges X windows, which
	  draw at their own size; positions and sizes are scaled both ways.

	Window titles are only shown as text.
*/


#include "xwm/renga-xwm.h"

#include "HaikuCompositor.h"
#include "HaikuOutput.h"
#include "RengaProtocols.h"
#include "WaylandEnv.h"

#include <Application.h>
#include <Screen.h>
#include <Window.h>

#include <algorithm>
#include <map>
#include <math.h>


static void configure(renga_xwm_window* x, BRect frame);


class XWindow: public BWindow {
public:
	XWindow(renga_xwm_window* x, BRect frame, const char* title,
		window_look look, window_feel feel, uint32 flags);

	renga_xwm_window* X() const {return fX;}
	void Forget() {fX = NULL;}

	//! from the window manager: the geometry it set, not to send back
	void SetGeometry(BRect frame);

	bool QuitRequested() override;
	void WindowActivated(bool active) override;
	void FrameMoved(BPoint where) override;
	void FrameResized(float width, float height) override;
	void DispatchMessage(BMessage* message, BHandler* target) override;

	BRect fSavedFrame;
	HaikuSurface* fSurface = NULL;
	bool fOverrideRedirect = false;
	bool fPendingShow = false;
		// a popup mapped while a native program was active (review of
		// #134): shown when one of the compositor's windows is activated
	bool fMaximized = false;
	bool fFullscreen = false;

private:
	void _Configure();

	renga_xwm_window* fX;
	BRect fConfigured;
};


static std::map<renga_xwm_window*, XWindow*> sWindows;


static XWindow* sActiveXWindow = NULL;
	// the active X window, if any, under the looper lock. Not a count: a
	// window that goes away while active gets no WindowActivated(false),
	// and a count left at 1 let every later popup show over native
	// programs (xwayland_popup_confined); it is cleared in
	// RengaXwmWindowUnmapped() instead. Only compared, never dereferenced.


//! Whether an X window is the active one (an X popup may show)
static bool
compositor_active()
{
	return sActiveXWindow != NULL;
}


/*!	Popups held back while a native program was active, shown now. On the
	looper thread (xwmShowPopupsMsg, posted by XWindow::WindowActivated()):
	a window thread must not show other windows while it holds the looper.
*/
extern "C" void
RengaXwmShowPendingPopups()
{
	// confirmation review of #134: a native program may have been
	// activated since the message was posted
	if (!compositor_active())
		return;
	for (auto& entry : sWindows) {
		XWindow* window = entry.second;
		if (window->fPendingShow) {
			window->fPendingShow = false;
			window->Show();
		}
	}
}


XWindow::XWindow(renga_xwm_window* x, BRect frame, const char* title,
	window_look look, window_feel feel, uint32 flags)
	:
	BWindow(frame, title, look, feel, flags),
	fX(x),
	fConfigured(frame)
{
}


void
XWindow::SetGeometry(BRect frame)
{
	// (on the Wayland looper; the window locks itself)
	fConfigured = frame;
	MoveTo(frame.LeftTop());
	ResizeTo(frame.Width(), frame.Height());
}


bool
XWindow::QuitRequested()
{
	WaylandEnv env(this);
	if (fX == NULL)
		return true;
	renga_xwm_window_close(fX);
	return false;
}


void
XWindow::WindowActivated(bool active)
{
	WaylandEnv env(this);
	if (active)
		sActiveXWindow = this;
	else if (sActiveXWindow == this)
		sActiveXWindow = NULL;
	if (active) {
		BMessage message(ServerHandler::xwmShowPopupsMsg);
		gServerMessenger.SendMessage(&message);
	}
	if (fX != NULL && Look() != B_NO_BORDER_WINDOW_LOOK)
		renga_xwm_window_activate(fX, active);
	else if (fX != NULL && active)
		renga_xwm_window_activate(fX, true);
}


void
XWindow::FrameMoved(BPoint where)
{
	_Configure();
}


void
XWindow::FrameResized(float width, float height)
{
	_Configure();
}


void
XWindow::_Configure()
{
	BRect frame = Frame();
	if (frame == fConfigured)
		return;
	fConfigured = frame;
	WaylandEnv env(this);
	if (fX == NULL)
		return;
	configure(fX, frame);
}


void
XWindow::DispatchMessage(BMessage* message, BHandler* target)
{
	// keys go to the surface's view (as WaylandWindow does), except the
	// screenshot key and the window switcher
	switch (message->what) {
		case B_KEY_UP:
		case B_UNMAPPED_KEY_UP:
		case B_KEY_DOWN:
		case B_UNMAPPED_KEY_DOWN:
		{
			int32 key;
			if (message->FindInt32("key", &key) == B_OK) {
				uint32 modifiers = (uint32)message->GetInt32("modifiers", 0);
				if (key == 0x0e
					|| ((modifiers & B_CONTROL_KEY) != 0 && key == 0x26)) {
					BWindow::DispatchMessage(message, target);
					return;
				}
			}
			target->MessageReceived(message);
			return;
		}
	}
	BWindow::DispatchMessage(message, target);
}


// #pragma mark - from the window manager


//! Renga's display scale for Xwayland (X pixels are logical pixels)
static float
x_scale()
{
	return HaikuClientScale(renga_xwm_client());
}


//! An X geometry on screen
static BRect
geometry(int16_t x, int16_t y, uint16_t width, uint16_t height)
{
	if (width == 0)
		width = 1;
	if (height == 0)
		height = 1;
	float scale = x_scale();
	return BRect(roundf(x * scale), roundf(y * scale),
		roundf((x + width) * scale) - 1, roundf((y + height) * scale) - 1);
}


/*!	review of #134: an override-redirect window kept on the screen (moved
	in, made smaller when it is larger than the screen)
*/
static BRect
on_screen(BRect frame)
{
	BRect screen = BScreen().Frame();
	if (frame.Width() > screen.Width())
		frame.right = frame.left + screen.Width();
	if (frame.Height() > screen.Height())
		frame.bottom = frame.top + screen.Height();
	if (frame.right > screen.right)
		frame.OffsetBy(screen.right - frame.right, 0);
	if (frame.bottom > screen.bottom)
		frame.OffsetBy(0, screen.bottom - frame.bottom);
	if (frame.left < screen.left)
		frame.OffsetBy(screen.left - frame.left, 0);
	if (frame.top < screen.top)
		frame.OffsetBy(0, screen.top - frame.top);
	return frame;
}


//! review of #134: a size limit in screen pixels, at most 32767
static float
size_limit(int32_t value, float scale, float none)
{
	if (value <= 0)
		return none;
	float limit = roundf(std::min<float>(value, 32767.0f) * scale) - 1;
	return std::min(limit, 32766.0f);
}


//! A frame on screen as an X geometry, sent to the window manager
static void
configure(renga_xwm_window* x, BRect frame)
{
	float scale = x_scale();
	int16_t left = (int16_t)lroundf(frame.left / scale);
	int16_t top = (int16_t)lroundf(frame.top / scale);
	uint16_t width = (uint16_t)std::max(1L, lroundf((frame.Width() + 1)
		/ scale));
	uint16_t height = (uint16_t)std::max(1L, lroundf((frame.Height() + 1)
		/ scale));
	renga_xwm_window_configure(x, left, top, width, height);
}


extern "C" void
RengaXwmWindowMapped(renga_xwm_window* x, void* haikuSurface,
	const struct renga_xwm_window_info* info)
{
	if (sWindows.find(x) != sWindows.end())
		return;
	HaikuSurface* surface = (HaikuSurface*)haikuSurface;
	if (surface == NULL || surface->View() != NULL)
		return;

	window_look look = B_TITLED_WINDOW_LOOK;
	window_feel feel = B_NORMAL_WINDOW_FEEL;
	uint32 flags = B_ASYNCHRONOUS_CONTROLS;
	if (info->override_redirect) {
		look = B_NO_BORDER_WINDOW_LOOK;
		feel = B_FLOATING_APP_WINDOW_FEEL;
		flags |= B_AVOID_FOCUS | B_NOT_MOVABLE | B_NOT_RESIZABLE;
	} else if (info->undecorated)
		look = B_NO_BORDER_WINDOW_LOOK;

	XWindow* parent = NULL;
	if (!info->override_redirect && info->parent != NULL) {
		auto found = sWindows.find(info->parent);
		if (found != sWindows.end()) {
			parent = found->second;
			feel = info->modal ? B_MODAL_SUBSET_WINDOW_FEEL
				: B_FLOATING_SUBSET_WINDOW_FEEL;
		}
	}
	if (info->min_width > 0 && info->min_width == info->max_width
		&& info->min_height > 0 && info->min_height == info->max_height) {
		flags |= B_NOT_RESIZABLE | B_NOT_ZOOMABLE;
	}

	BRect frame = geometry(info->x, info->y, info->width, info->height);
	bool moved = false;
	if (info->override_redirect) {
		BRect kept = on_screen(frame);
		moved = kept != frame;
		frame = kept;
	}
	XWindow* window = new XWindow(x, frame, info->title, look, feel, flags);
	window->fOverrideRedirect = info->override_redirect;
	if (moved)
		configure(x, frame);
	if (info->min_width > 0 || info->max_width > 0) {
		float scale = x_scale();
		window->SetSizeLimits(size_limit(info->min_width, scale, 0),
			size_limit(info->max_width, scale, 32766),
			size_limit(info->min_height, scale, 0),
			size_limit(info->max_height, scale, 32766));
	}
	if (parent != NULL)
		window->AddToSubset(parent);
	surface->AttachWindow(window);
	window->fSurface = surface;
	// the buffer came before the view (the commit that mapped it): size
	// and draw it now
	if (window->Lock()) {
		BSize size = surface->Size();
		if (size.width >= 0 && size.height >= 0)
			surface->View()->ResizeTo(size.width, size.height);
		window->Unlock();
	}
	surface->Invalidate();
	sWindows[x] = window;
	if (info->fullscreen)
		RengaXwmWindowRequestFullscreen(x, true);
	else if (info->maximized)
		RengaXwmWindowRequestMaximize(x, true);
	if (info->override_redirect && !compositor_active()) {
		// review of #134: app_server shows a new app-floating window even
		// while another program is in front; a popup waits until one of
		// the compositor's windows is active again
		window->fPendingShow = true;
		return;
	}
	window->Show();
}


static XWindow*
window_for(renga_xwm_window* x)
{
	auto found = sWindows.find(x);
	return found != sWindows.end() ? found->second : NULL;
}


extern "C" void
RengaXwmWindowUnmapped(renga_xwm_window* x)
{
	XWindow* window = window_for(x);
	if (window == NULL)
		return;
	sWindows.erase(x);
	window->Forget();
	if (sActiveXWindow == window)
		sActiveXWindow = NULL;
	// the surface's view goes with the window; the surface stays (X can
	// map the window again)
	if (window->fSurface != NULL)
		window->fSurface->Detach();
	window->fSurface = NULL;
	if (window->Thread() < 0) {
		if (window->Lock())
			window->Quit();
	} else
		window->PostMessage(B_QUIT_REQUESTED);
}


extern "C" void
RengaXwmWindowSetTitle(renga_xwm_window* x, const char* title)
{
	XWindow* window = window_for(x);
	if (window != NULL)
		window->SetTitle(title);
}


extern "C" void
RengaXwmWindowConfigureRequest(renga_xwm_window* x, int16_t left,
	int16_t top, uint16_t width, uint16_t height)
{
	XWindow* window = window_for(x);
	if (window == NULL)
		return;
	BRect frame = geometry(left, top, width, height);
	if (window->fOverrideRedirect) {
		// kept on the screen; X hears of it only when it was moved
		BRect kept = on_screen(frame);
		window->SetGeometry(kept);
		if (kept != frame)
			configure(x, kept);
		return;
	}
	window->SetGeometry(frame);
	// a managed window: the window manager answers with the geometry it
	// gave (a ConfigureNotify), as ICCCM asks
	configure(x, frame);
}


extern "C" void
RengaXwmWindowRequestFullscreen(renga_xwm_window* x, bool fullscreen)
{
	XWindow* window = window_for(x);
	if (window == NULL || window->fFullscreen == fullscreen)
		return;
	BRect frame;
	if (fullscreen) {
		window->fSavedFrame = window->Frame();
		frame = BScreen(window).Frame();
		window->SetLook(B_NO_BORDER_WINDOW_LOOK);
	} else {
		frame = window->fSavedFrame;
		window->SetLook(B_TITLED_WINDOW_LOOK);
	}
	window->fFullscreen = fullscreen;
	window->SetGeometry(frame);
	renga_xwm_window_set_fullscreen(x, fullscreen);
	configure(x, frame);
}


extern "C" void
RengaXwmWindowRequestMaximize(renga_xwm_window* x, bool maximized)
{
	XWindow* window = window_for(x);
	if (window == NULL || window->fMaximized == maximized
		|| window->fFullscreen) {
		return;
	}
	BRect frame;
	if (maximized) {
		window->fSavedFrame = window->Frame();
		BRect usable = HaikuOutputUsableFrame(window->Frame());
		BRect decorator = window->Look() == B_TITLED_WINDOW_LOOK
			? window->DecoratorFrame() : window->Frame();
		BRect current = window->Frame();
		frame = BRect(usable.left + (current.left - decorator.left),
			usable.top + (current.top - decorator.top),
			usable.right - (decorator.right - current.right),
			usable.bottom - (decorator.bottom - current.bottom));
	} else
		frame = window->fSavedFrame;
	window->fMaximized = maximized;
	window->SetGeometry(frame);
	renga_xwm_window_set_maximized(x, maximized);
	configure(x, frame);
}


extern "C" void
RengaXwmWindowRequestMinimize(renga_xwm_window* x, bool minimized)
{
	XWindow* window = window_for(x);
	if (window == NULL)
		return;
	window->Minimize(minimized);
	renga_xwm_window_set_minimized(x, minimized);
}


extern "C" void
RengaXwmWindowRequestActivate(renga_xwm_window* x)
{
	XWindow* window = window_for(x);
	if (window != NULL)
		window->Activate(true);
}


extern "C" void
RengaXwmWindowDestroyed(renga_xwm_window* x)
{
	RengaXwmWindowUnmapped(x);
}
