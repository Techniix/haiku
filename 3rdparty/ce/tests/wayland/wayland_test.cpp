/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest test: Renga's Wayland compositor (roadmap F-43 phase C), as a
	native Wayland client sees it over the socket. The client is linked
	against Renga's libwayland (src/libs/wayland, socket transport).

	  compositor          the compositor runs (launch_daemon starts it; the
	                      test starts it itself if the job is off)
	  socket              $XDG_RUNTIME_DIR/wayland-0 is a socket
	  runtime_private     (fix/xdg-runtime-private) XDG_RUNTIME_DIR is
	                      /boot/system/var/run/user/<uid>, not in the
	                      shared /tmp: a directory of the user's, 0700; a
	                      process of another uid cannot connect to
	                      wayland-0 or the bus there
	  xwayland_default_on (batch 18, R12b) with no choice in the settings,
	                      X0 listens and SetupEnvironment sets DISPLAY
	  xwayland_setting_untouched "Screen --wayland on" writes no xwayland
	                      line (review of #132)
	  xwayland_bare_line  a bare "xwayland" line: SetupEnvironment sets
	                      DISPLAY (review of #132)
	  xwayland_switch_on  "Screen --xwayland on" and a compositor restart
	                      make <runtime>/X0
	  xwayland_on_demand  Xwayland's socket <runtime>/X0 is
	                      the user's 0600 socket; no Xwayland runs until
	                      a client connects; with the cookie from
	                      <runtime>/Xauthority the setup succeeds (vendor
	                      "Renga") and Xwayland runs
	  xwayland_map_after_start (fix/xwm-stall) Xwayland started 10 times for
	                      a client that maps a window at once: the window
	                      manager maps it within 3 s every time
	  xwayland_draw       an X11 client's window and rectangle read back
	                      (GetImage) in their colours
	  xwayland_window     (R12b) an X11 window shows as a Renga window with
	                      its title and its colour on screen (screenshot
	                      xwayland_window)
	  xwayland_stress     4 clients map and destroy 48 X windows quickly;
	                      the compositor stays the same team
	  xwayland_input      a click and a key reach the X window
	  xwayland_clipboard_background (review of #134) a client without the
	                      focused window can neither read the Haiku
	                      clipboard nor put its CLIPBOARD on it
	  xwayland_paste_limits unfinished INCR pastes are limited per client
	                      and time out after 10 s
	  xwayland_popup_confined an X popup cannot cover an active native
	                      window; one off the screen is clamped onto it
	  xwayland_huge_hints a 2^30 minimum size does not reach the window
	  xwayland_comment_line "xwayland false # ..." is off for
	                      SetupEnvironment too
	  xwayland_clipboard_to_x     Haiku clipboard text pasted in X
	  xwayland_clipboard_to_haiku X CLIPBOARD text on the Haiku clipboard
	  xwayland_cookie_kept after Xwayland ends, the cookie is unchanged and
	                      the next start takes it (one cookie per
	                      compositor start; review of #132)
	  xwayland_no_cookie  a client without the cookie is refused
	  xwayland_other_uid  uid 1001 cannot connect to X0 (EACCES)
	  xwayland_no_tmp_socket no /tmp/.X11-unix/X0
	  xwayland_auth_file  <runtime>/Xauthority is the user's 0600 file with
	                      a 16-byte cookie
	  xwayland_switch_off "Screen --xwayland off" and a restart remove X0
	                      (all four skipped, with a CE-INFO line, without
	                      RengaPorts' xwayland package in the image)
	  runtime_checks      (review of PR #121) the runtime directory check:
	                      the user's 0700 and 0755 (made 0700) are taken,
	                      0777, a link and another uid's are refused
	  connect             wl_display_connect() and a roundtrip
	  globals             wl_compositor, wl_subcompositor, wl_shm, wl_seat,
	                      wl_data_device_manager, xdg_wm_base, wp_viewporter
	                      and at least one wl_output are offered
	  outputs             one wl_output per screen, whose current mode is
	                      the screen's size
	  shm_formats         wl_shm offers ARGB8888 and XRGB8888
	  shm_window          an xdg_toplevel with a wl_shm buffer in a memfd is
	                      configured and appears: the screen shows its
	                      colour (BScreen::GetBitmap), and the harness saves
	                      a screenshot (screen-wayland_shm_window)
	  clients_list        (batch 12) the compositor's client list
	                      (kMsgListWaylandClients) has this client: the
	                      app_id it set, its signature, its process and one
	                      client token, the token of the compositor's
	                      window with the test window's title
	  clients_deskbar     the Deskbar has an entry of its own for it whose
	                      window menu lists exactly that window (the
	                      harness hook kTestWaylandClients)
	  clients_switch      the Renguin switch "deskbar_entries" off: the
	                      compositor's list is empty and the entry goes;
	                      on again: it comes back
	  switcher_list       (batch 13) the window switcher (Ctrl+Tab) has a
	                      group of its own for this program, with its icon
	                      and exactly the test window (harness hook
	                      kTestSwitcher)
	  switcher_activate   switching to that group brings that window, not
	                      another of the compositor's, to the front
	  toplevel_gone_resize (batch 14) a resize queued for a window whose
	                      xdg_toplevel the client destroyed does not crash
	                      the compositor
	  shm_pools_many      (#134 review) one client holds 300 wl_shm pools
	                      (each keeps a descriptor in the compositor; the
	                      default table has 256): no error, it still works
	  shm_pools_cap       another client making 1100 gets a wl_shm
	                      invalid_fd protocol error at the cap (1024), and
	                      only it: the first client and the compositor live
	  shm_pools_budget    two more clients hold 1000 pools each; a third
	                      making 1000 gets the error at the budget of all
	                      clients (3072), and only it
	  killed_mid_frame    (fix/wayland-flush-from-window-thread) 200
	                      clients SIGKILLed while they draw: the same
	                      compositor team lives through them and answers
	                      (and a CE-INFO line with the frame callback
	                      latency over 100 frames)
	  switcher_switch     the Deskbar setting "Window switcher lists Linux
	                      programs" off: the group goes; on again: it is back
	  clipboard_to_native a wl_data_source set as the selection lands in the
	                      system clipboard as text/plain
	  clipboard_from_native text put on the system clipboard reaches the
	                      client as a selection offer it can read
	  linux_client        (when the image has Renguin's Linux root) a Linux
	                      Wayland client, musl with Alpine's
	                      libwayland-client, under Renguin: it connects,
	                      sees the globals and shows its wl_shm window,
	                      whose colour appears on the screen (screenshot
	                      screen-wayland_linux_window)
	  linux_clipboard     its selection reaches the system clipboard (the
	                      compositor reads it over a pipe it passes with
	                      SCM_RIGHTS through Renguin)
	  linux_sdl_window    (batch 14, renga-* images: the Debian root's gl
	                      layer) a 64-bit SDL2 game on Debian's glibc,
	                      through Renguin's chroot(), in a window: SDL's
	                      Wayland driver, GLES on Mesa's llvmpipe; its
	                      background covers the window on the screen, it
	                      exits 0 after at least 100 frames
	                      (screenshot screen-wayland_linux_sdl_window)
	  disconnect          the same compositor team keeps running after the
	                      client and its objects go away
	  switch_off          "Screen --wayland off" (the Screen preferences'
	                      "Show Wayland programs" switch) stops the
	                      compositor through the launch daemon, writes
	                      "disabled" to ~/config/settings/Renga/wayland and
	                      the socket goes away
	  switch_on           "Screen --wayland on" starts it again; a client
	                      connects; the harness saves a screenshot of the
	                      Screen preferences with the switch
	                      (screen-wayland_switch)

	Output format: see 3rdparty/ce/README.md.
*/


#include <Application.h>
#include <Bitmap.h>
#include <AutoLocker.h>
#include <Clipboard.h>
#include <Control.h>
#include <Entry.h>
#include <FindDirectory.h>
#include <Path.h>
#include <Roster.h>
#include <Screen.h>
#include <View.h>
#include <Window.h>
#include <image.h>
#include <WindowInfo.h>
#include <wayland_clients.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"

#include <RuntimeDirectory.h>


#define SUITE "wayland"

static const char* kCompositorSignature
	= "application/x-vnd.Renga-WaylandCompositor";
// The user's runtime directory (fix/xdg-runtime-private): out of the
// shared /tmp, 0700, the user's own
static std::string
runtime_dir_default()
{
	char path[64];
	snprintf(path, sizeof(path), "/boot/system/var/run/user/%d",
		(int)getuid());
	return path;
}

// The window: an unusual colour the desktop does not show anywhere else.
static const int32 kWidth = 240;
static const int32 kHeight = 160;
static const uint32 kColor = 0x00129a5e;		// XRGB8888
static const char* kAppId = "renga-wayland-test";

static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[600];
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


// #pragma mark - client state


struct OutputInfo {
	wl_output*	output;
	int32		width;
	int32		height;
	bool		done;
};

struct Client {
	wl_display*		display = NULL;
	wl_registry*	registry = NULL;
	wl_compositor*	compositor = NULL;
	wl_shm*			shm = NULL;
	wl_seat*		seat = NULL;
	wl_data_device_manager* dataDeviceManager = NULL;
	xdg_wm_base*	wmBase = NULL;
	std::vector<std::string> globals;
	std::vector<OutputInfo*> outputs;
	bool			argb = false;
	bool			xrgb = false;

	// window
	bool			configured = false;
	uint32			configureSerial = 0;

	// selection
	wl_data_offer*	pendingOffer = NULL;
	std::vector<std::string> pendingTypes;
	wl_data_offer*	selection = NULL;
	std::vector<std::string> selectionTypes;
	int				selections = 0;
};


static void
output_geometry(void*, wl_output*, int32_t, int32_t, int32_t, int32_t,
	int32_t, const char*, const char*, int32_t)
{
}


static void
output_mode(void* data, wl_output*, uint32_t flags, int32_t width,
	int32_t height, int32_t)
{
	OutputInfo* info = (OutputInfo*)data;
	if ((flags & WL_OUTPUT_MODE_CURRENT) != 0) {
		info->width = width;
		info->height = height;
	}
}


static void
output_done(void* data, wl_output*)
{
	((OutputInfo*)data)->done = true;
}


static void
output_scale(void*, wl_output*, int32_t)
{
}


static const wl_output_listener kOutputListener = {
	output_geometry, output_mode, output_done, output_scale
};


static void
shm_format(void* data, wl_shm*, uint32_t format)
{
	Client* client = (Client*)data;
	if (format == WL_SHM_FORMAT_ARGB8888)
		client->argb = true;
	if (format == WL_SHM_FORMAT_XRGB8888)
		client->xrgb = true;
}


static const wl_shm_listener kShmListener = { shm_format };


static void
wm_base_ping(void*, xdg_wm_base* base, uint32_t serial)
{
	xdg_wm_base_pong(base, serial);
}


static const xdg_wm_base_listener kWmBaseListener = { wm_base_ping };


static void
registry_global(void* data, wl_registry* registry, uint32_t name,
	const char* interface, uint32_t version)
{
	Client* client = (Client*)data;
	client->globals.push_back(interface);
	if (strcmp(interface, "wl_compositor") == 0) {
		client->compositor = (wl_compositor*)wl_registry_bind(registry, name,
			&wl_compositor_interface, 1);
	} else if (strcmp(interface, "wl_shm") == 0) {
		client->shm = (wl_shm*)wl_registry_bind(registry, name,
			&wl_shm_interface, 1);
		wl_shm_add_listener(client->shm, &kShmListener, client);
	} else if (strcmp(interface, "wl_seat") == 0) {
		client->seat = (wl_seat*)wl_registry_bind(registry, name,
			&wl_seat_interface, 1);
	} else if (strcmp(interface, "wl_data_device_manager") == 0) {
		client->dataDeviceManager = (wl_data_device_manager*)
			wl_registry_bind(registry, name, &wl_data_device_manager_interface,
				version < 3 ? version : 3);
	} else if (strcmp(interface, "xdg_wm_base") == 0) {
		client->wmBase = (xdg_wm_base*)wl_registry_bind(registry, name,
			&xdg_wm_base_interface, 1);
		xdg_wm_base_add_listener(client->wmBase, &kWmBaseListener, client);
	} else if (strcmp(interface, "wl_output") == 0) {
		OutputInfo* info = new OutputInfo { NULL, 0, 0, false };
		info->output = (wl_output*)wl_registry_bind(registry, name,
			&wl_output_interface, version < 2 ? version : 2);
		wl_output_add_listener(info->output, &kOutputListener, info);
		client->outputs.push_back(info);
	}
}


static void
registry_global_remove(void*, wl_registry*, uint32_t)
{
}


static const wl_registry_listener kRegistryListener = {
	registry_global, registry_global_remove
};


static bool
has_global(Client& client, const char* name)
{
	for (const std::string& global : client.globals) {
		if (global == name)
			return true;
	}
	return false;
}


//! Dispatches events for up to \a timeout microseconds or until \a done.
static void
dispatch_until(Client& client, bigtime_t timeout, bool* done)
{
	bigtime_t end = system_time() + timeout;
	while ((done == NULL || !*done) && system_time() < end) {
		wl_display_flush(client.display);
		if (wl_display_prepare_read(client.display) != 0) {
			wl_display_dispatch_pending(client.display);
			continue;
		}
		struct pollfd pollFD = { wl_display_get_fd(client.display), POLLIN,
			0 };
		int remaining = (int)((end - system_time()) / 1000);
		if (remaining < 1)
			remaining = 1;
		if (poll(&pollFD, 1, remaining > 50 ? 50 : remaining) > 0)
			wl_display_read_events(client.display);
		else
			wl_display_cancel_read(client.display);
		wl_display_dispatch_pending(client.display);
	}
}


// #pragma mark - window


static void
xdg_surface_configure(void* data, xdg_surface*, uint32_t serial)
{
	Client* client = (Client*)data;
	client->configured = true;
	client->configureSerial = serial;
}


static const xdg_surface_listener kXdgSurfaceListener = {
	xdg_surface_configure
};


static void
toplevel_configure(void*, xdg_toplevel*, int32_t, int32_t, wl_array*)
{
}


static void
toplevel_close(void*, xdg_toplevel*)
{
}


static const xdg_toplevel_listener kToplevelListener = {
	toplevel_configure, toplevel_close
};


//! Counts the screen's pixels of the colour (in B_RGB32 byte order).
static int32
count_pixels(uint8 blue, uint8 green, uint8 red)
{
	BScreen screen;
	BBitmap* bitmap = NULL;
	if (screen.GetBitmap(&bitmap, false) != B_OK || bitmap == NULL)
		return -1;
	int32 count = 0;
	if (bitmap->ColorSpace() == B_RGB32 || bitmap->ColorSpace() == B_RGBA32) {
		const uint8* bits = (const uint8*)bitmap->Bits();
		int32 width = bitmap->Bounds().IntegerWidth() + 1;
		int32 height = bitmap->Bounds().IntegerHeight() + 1;
		for (int32 y = 0; y < height; y++) {
			const uint8* row = bits + y * bitmap->BytesPerRow();
			for (int32 x = 0; x < width; x++) {
				const uint8* pixel = row + x * 4;
				if (pixel[0] == blue && pixel[1] == green && pixel[2] == red)
					count++;
			}
		}
	} else
		count = -2;
	delete bitmap;
	return count;
}


static void
window_test(Client& client)
{
	if (client.compositor == NULL || client.shm == NULL
		|| client.wmBase == NULL) {
		report("shm_window", false, "missing globals");
		return;
	}

	size_t size = kWidth * kHeight * 4;
	int fd = memfd_create("wayland-test", MFD_CLOEXEC | MFD_ALLOW_SEALING);
	if (fd < 0 || ftruncate(fd, size) != 0) {
		report("shm_window", false, "memfd: %s", strerror(errno));
		return;
	}
	uint32* pixels = (uint32*)mmap(NULL, size, PROT_READ | PROT_WRITE,
		MAP_SHARED, fd, 0);
	if (pixels == MAP_FAILED) {
		report("shm_window", false, "mmap: %s", strerror(errno));
		close(fd);
		return;
	}
	for (size_t i = 0; i < size / 4; i++)
		pixels[i] = kColor;

	wl_shm_pool* pool = wl_shm_create_pool(client.shm, fd, size);
	wl_buffer* buffer = wl_shm_pool_create_buffer(pool, 0, kWidth, kHeight,
		kWidth * 4, WL_SHM_FORMAT_XRGB8888);
	wl_surface* surface = wl_compositor_create_surface(client.compositor);
	xdg_surface* xdgSurface = xdg_wm_base_get_xdg_surface(client.wmBase,
		surface);
	xdg_surface_add_listener(xdgSurface, &kXdgSurfaceListener, &client);
	xdg_toplevel* toplevel = xdg_surface_get_toplevel(xdgSurface);
	xdg_toplevel_add_listener(toplevel, &kToplevelListener, &client);
	xdg_toplevel_set_title(toplevel, "Renga Wayland test");
	xdg_toplevel_set_app_id(toplevel, kAppId);
	wl_surface_commit(surface);

	dispatch_until(client, 10000000, &client.configured);
	if (!client.configured) {
		report("shm_window", false, "no xdg_surface.configure in 10 s");
		return;
	}
	xdg_surface_ack_configure(xdgSurface, client.configureSerial);
	wl_surface_attach(surface, buffer, 0, 0);
	wl_surface_damage(surface, 0, 0, kWidth, kHeight);
	wl_surface_commit(surface);
	wl_display_roundtrip(client.display);

	int32 found = 0;
	for (int attempt = 0; attempt < 20; attempt++) {
		dispatch_until(client, 250000, NULL);
		found = count_pixels(0x5e, 0x9a, 0x12);
		if (found >= kWidth * kHeight * 9 / 10)
			break;
	}
	printf("CE-HOST screenshot wayland_shm_window\n");
	fflush(stdout);
	dispatch_until(client, 1000000, NULL);
	report("shm_window", found >= kWidth * kHeight * 9 / 10,
		"configured (serial %u), %d of %d pixels of the buffer's colour on "
		"the screen", client.configureSerial, (int)found,
		(int)(kWidth * kHeight));
	// The window stays until the client disconnects.
}


// #pragma mark - toplevel gone, resize queued (batch 14)


/*!	wayland.toplevel_gone_resize: a second window whose xdg_toplevel the
	client destroys while a resize is still queued for its BWindow (the
	compositor's harness hook 'RgTz' posts one right then). The compositor
	crashed in WaylandWindow::FrameResized() on the old code (a hardware
	report with Linux Chromium); it must keep running, the same team, and
	still answer.
*/
static bool compositor_client(BMessage& list, BMessage& entry);


static void
toplevel_gone_test(Client& client)
{
	BMessenger compositor(kCompositorSignature);
	team_id before = be_roster->TeamFor(kCompositorSignature);
	BMessage arm('RgTz');
	BMessage armed;
	compositor.SendMessage(&arm, &armed, 5000000, 5000000);

	const int32 kSide = 64;
	size_t size = kSide * kSide * 4;
	int fd = memfd_create("wayland-gone", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) != 0) {
		report("toplevel_gone_resize", false, "memfd: %s", strerror(errno));
		return;
	}
	wl_shm_pool* pool = wl_shm_create_pool(client.shm, fd, size);
	wl_buffer* buffer = wl_shm_pool_create_buffer(pool, 0, kSide, kSide,
		kSide * 4, WL_SHM_FORMAT_XRGB8888);
	wl_surface* surface = wl_compositor_create_surface(client.compositor);
	xdg_surface* xdgSurface = xdg_wm_base_get_xdg_surface(client.wmBase,
		surface);
	client.configured = false;
	xdg_surface_add_listener(xdgSurface, &kXdgSurfaceListener, &client);
	xdg_toplevel* toplevel = xdg_surface_get_toplevel(xdgSurface);
	xdg_toplevel_add_listener(toplevel, &kToplevelListener, &client);
	xdg_toplevel_set_title(toplevel, "Renga Wayland gone");
	wl_surface_commit(surface);
	dispatch_until(client, 10000000, &client.configured);
	xdg_surface_ack_configure(xdgSurface, client.configureSerial);
	wl_surface_attach(surface, buffer, 0, 0);
	wl_surface_commit(surface);
	wl_display_roundtrip(client.display);
	snooze(500000);

	// Chromium's order: the toplevel goes first
	xdg_toplevel_destroy(toplevel);
	wl_display_roundtrip(client.display);
	snooze(2000000);
	xdg_surface_destroy(xdgSurface);
	wl_surface_destroy(surface);
	wl_buffer_destroy(buffer);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_display_roundtrip(client.display);
	snooze(1000000);

	team_id after = be_roster->TeamFor(kCompositorSignature);
	BMessage list;
	BMessage entry;
	bool answers = compositor_client(list, entry);
	report("toplevel_gone_resize", armed.GetBool("armed", false)
			&& before >= 0 && after == before && answers,
		"hook armed %d; compositor team %d before, %d after; still answers "
		"%d", (int)armed.GetBool("armed", false), (int)before, (int)after,
		(int)answers);
}


// #pragma mark - wl_shm pool limits (#134 review)


static bool
connect_client(Client& client)
{
	client.display = wl_display_connect(NULL);
	if (client.display == NULL)
		return false;
	client.registry = wl_display_get_registry(client.display);
	wl_registry_add_listener(client.registry, &kRegistryListener, &client);
	wl_display_roundtrip(client.display);
	wl_display_roundtrip(client.display);
	return client.shm != NULL;
}


/*!	Makes up to \a count pools of 4 KiB in \a client, with a roundtrip
	after every 50. Returns the number made before the first error.
*/
static int
make_pools(Client& client, int count, std::vector<wl_shm_pool*>& pools)
{
	int made = 0;
	while (made < count) {
		int fd = memfd_create("wayland-pools", MFD_CLOEXEC);
		if (fd < 0 || ftruncate(fd, 4096) != 0) {
			if (fd >= 0)
				close(fd);
			break;
		}
		pools.push_back(wl_shm_create_pool(client.shm, fd, 4096));
		close(fd);
			// libwayland sends a copy
		made++;
		if (made % 50 == 0 && wl_display_roundtrip(client.display) < 0)
			break;
	}
	wl_display_roundtrip(client.display);
	return made;
}


static void
shm_pool_limits_test()
{
	team_id before = be_roster->TeamFor(kCompositorSignature);

	Client many;
	std::vector<wl_shm_pool*> held;
	bool connected = connect_client(many);
	int made = connected ? make_pools(many, 300, held) : 0;
	int manyError = connected ? wl_display_get_error(many.display) : -1;
	report("shm_pools_many", connected && made == 300 && manyError == 0,
		"one client with 300 pools: connected %d, %d made, error %d (%s)",
		(int)connected, made, manyError, strerror(manyError));

	Client greedy;
	std::vector<wl_shm_pool*> greedyPools;
	bool greedyConnected = connect_client(greedy);
	int greedyMade = greedyConnected
		? make_pools(greedy, 1100, greedyPools) : 0;
	int greedyError = greedyConnected
		? wl_display_get_error(greedy.display) : -1;
	const wl_interface* interface = NULL;
	uint32_t objectID = 0;
	uint32_t code = greedyConnected && greedyError == EPROTO
		? wl_display_get_protocol_error(greedy.display, &interface, &objectID)
		: 0;
	bool othersLive = connected && wl_display_roundtrip(many.display) >= 0
		&& wl_display_get_error(many.display) == 0;
	team_id after = be_roster->TeamFor(kCompositorSignature);
	report("shm_pools_cap", greedyConnected && greedyError == EPROTO
			&& interface == &wl_shm_interface
			&& code == WL_SHM_ERROR_INVALID_FD && greedyMade >= 1024
			&& othersLive && before >= 0 && after == before,
		"a client making 1100: %d made, error %d (%s), protocol error %s "
		"%u; the other client %s; compositor team %d before, %d after "
		"(want EPROTO wl_shm %d at the cap of 1024, the rest unharmed)",
		greedyMade, greedyError, strerror(greedyError),
		interface != NULL ? interface->name : "none", (unsigned)code,
		othersLive ? "works" : "FAILS", (int)before, (int)after,
		(int)WL_SHM_ERROR_INVALID_FD);

	if (greedyConnected)
		wl_display_disconnect(greedy.display);

	// the budget of all clients (3072): two more clients hold 1000 each
	// (2300 with the first's 300), a third making 1000 gets the error near
	// the 772nd, and only it
	Client holders[2];
	std::vector<wl_shm_pool*> holderPools[2];
	int holdersMade = 0;
	for (int i = 0; i < 2; i++) {
		if (connect_client(holders[i]))
			holdersMade += make_pools(holders[i], 1000, holderPools[i]);
	}
	Client over;
	std::vector<wl_shm_pool*> overPools;
	bool overConnected = connect_client(over);
	int overMade = overConnected ? make_pools(over, 1000, overPools) : 0;
	int overError = overConnected ? wl_display_get_error(over.display) : -1;
	interface = NULL;
	code = overConnected && overError == EPROTO
		? wl_display_get_protocol_error(over.display, &interface, &objectID)
		: 0;
	bool holdersLive = true;
	for (int i = 0; i < 2; i++) {
		holdersLive = holdersLive && holders[i].display != NULL
			&& wl_display_roundtrip(holders[i].display) >= 0
			&& wl_display_get_error(holders[i].display) == 0;
	}
	othersLive = connected && wl_display_roundtrip(many.display) >= 0
		&& wl_display_get_error(many.display) == 0;
	after = be_roster->TeamFor(kCompositorSignature);
	report("shm_pools_budget", holdersMade == 2000 && overConnected
			&& overError == EPROTO && interface == &wl_shm_interface
			&& code == WL_SHM_ERROR_INVALID_FD && overMade < 1000
			&& holdersLive && othersLive && after == before,
		"two clients holding %d pools, a third making 1000: %d made, error "
		"%d (%s), protocol error %s %u; the holders %s, the first client "
		"%s; compositor team %d before, %d after (want the third alone to "
		"get EPROTO wl_shm %d at the budget of 3072)", holdersMade,
		overMade, overError, strerror(overError),
		interface != NULL ? interface->name : "none", (unsigned)code,
		holdersLive ? "work" : "FAIL", othersLive ? "works" : "FAILS",
		(int)before, (int)after, (int)WL_SHM_ERROR_INVALID_FD);
	if (overConnected)
		wl_display_disconnect(over.display);
	for (int i = 0; i < 2; i++) {
		if (holders[i].display != NULL)
			wl_display_disconnect(holders[i].display);
	}

	if (connected) {
		for (wl_shm_pool* pool : held)
			wl_shm_pool_destroy(pool);
		wl_display_roundtrip(many.display);
		wl_display_disconnect(many.display);
	}
}


// #pragma mark - killed mid-frame (fix/wayland-flush-from-window-thread)


/*!	One child's client: a toplevel that draws frames as fast as it can
	until it is killed. Writes one byte to \a ready once it draws.
*/
static void
mid_frame_child(int ready, int round)
{
	Client client;
	client.display = wl_display_connect(NULL);
	if (client.display == NULL)
		_exit(2);
	client.registry = wl_display_get_registry(client.display);
	wl_registry_add_listener(client.registry, &kRegistryListener, &client);
	wl_display_roundtrip(client.display);
	if (client.compositor == NULL || client.shm == NULL
		|| client.wmBase == NULL) {
		_exit(3);
	}
	const int32 width = 160, height = 120;
	size_t size = width * height * 4;
	int fd = memfd_create("wayland-mid-frame", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) != 0)
		_exit(4);
	uint32* pixels = (uint32*)mmap(NULL, size, PROT_READ | PROT_WRITE,
		MAP_SHARED, fd, 0);
	if (pixels == MAP_FAILED)
		_exit(5);
	wl_shm_pool* pool = wl_shm_create_pool(client.shm, fd, size);
	wl_buffer* buffer = wl_shm_pool_create_buffer(pool, 0, width, height,
		width * 4, WL_SHM_FORMAT_XRGB8888);
	wl_surface* surface = wl_compositor_create_surface(client.compositor);
	xdg_surface* xdgSurface = xdg_wm_base_get_xdg_surface(client.wmBase,
		surface);
	xdg_surface_add_listener(xdgSurface, &kXdgSurfaceListener, &client);
	xdg_toplevel* toplevel = xdg_surface_get_toplevel(xdgSurface);
	xdg_toplevel_add_listener(toplevel, &kToplevelListener, &client);
	xdg_toplevel_set_title(toplevel, "Renga Wayland mid-frame");
	wl_surface_commit(surface);
	dispatch_until(client, 5000000, &client.configured);
	if (!client.configured)
		_exit(6);
	xdg_surface_ack_configure(xdgSurface, client.configureSerial);
	bool told = false;
	for (uint32 frame = 0;; frame++) {
		uint32 color = (frame * 2654435761u + round) & 0x00ffffff;
		for (size_t i = 0; i < size / 4; i++)
			pixels[i] = color;
		wl_surface_attach(surface, buffer, 0, 0);
		wl_surface_damage(surface, 0, 0, width, height);
		wl_surface_commit(surface);
		wl_display_flush(client.display);
		wl_display_dispatch_pending(client.display);
		if (!told) {
			char c = 'd';
			if (write(ready, &c, 1) != 1)
				_exit(7);
			told = true;
		}
		snooze(1000);
	}
}


/*!	wayland.killed_mid_frame: 200 clients, one after the other, each
	SIGKILLed while it draws (after 0-40 ms). The compositor crashed now
	and then when a Linux Chromium went away during a frame (runs
	20261204-124810 and -141715: a double free in libwayland's
	destroy_resource(), under wl_display_flush_clients() called from
	WaylandView::Draw() in a window thread). The same compositor team must
	live through all of them and still answer.
*/
static void
killed_mid_frame_test()
{
	team_id before = be_roster->TeamFor(kCompositorSignature);
	const int kRounds = 200;
	int drawn = 0;
	int failedChildren = 0;
	team_id after = before;
	srand((unsigned)system_time());
	for (int round = 0; round < kRounds && after == before; round++) {
		int ready[2];
		if (pipe(ready) != 0)
			break;
		pid_t child = fork();
		if (child == 0) {
			close(ready[0]);
			mid_frame_child(ready[1], round);
			_exit(0);
		}
		close(ready[1]);
		struct pollfd pollFD = { ready[0], POLLIN, 0 };
		char c;
		if (poll(&pollFD, 1, 10000) > 0 && read(ready[0], &c, 1) == 1) {
			drawn++;
			snooze((rand() % 41) * 1000);
		} else
			failedChildren++;
		close(ready[0]);
		kill(child, SIGKILL);
		waitpid(child, NULL, 0);
		if (round % 20 == 19) {
			after = be_roster->TeamFor(kCompositorSignature);
			printf("CE-INFO wayland killed_mid_frame: %d rounds, compositor "
				"team %d\n", round + 1, (int)after);
			fflush(stdout);
		}
	}
	snooze(1000000);
	after = be_roster->TeamFor(kCompositorSignature);
	BMessenger compositor(kCompositorSignature);
	BMessage request(kMsgListWaylandClients);
	BMessage reply;
	bool answers = compositor.SendMessage(&request, &reply, 5000000, 5000000)
			== B_OK && reply.what == kMsgWaylandClients;
	report("killed_mid_frame", before >= 0 && after == before && answers
			&& drawn >= kRounds * 9 / 10,
		"%d of %d clients drew before they were killed (%d did not); "
		"compositor team %d before, %d after; still answers %d", drawn,
		kRounds, failedChildren, (int)before, (int)after, (int)answers);
}


static void
frame_done(void* data, wl_callback* callback, uint32_t)
{
	*(bigtime_t*)data = system_time();
	wl_callback_destroy(callback);
}


static const wl_callback_listener kFrameListener = { frame_done };


/*!	Informational (fix/wayland-flush-from-window-thread): the time from a
	commit with a frame callback to its "done", 100 frames. The callbacks
	are sent from the window's thread (WaylandView::Pulse() or Draw()), so
	this shows what that thread's flush costs. A CE-INFO line, not a check.
*/
static void
frame_latency_info(Client& client)
{
	const int32 width = 64, height = 64;
	size_t size = width * height * 4;
	int fd = memfd_create("wayland-latency", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) != 0)
		return;
	wl_shm_pool* pool = wl_shm_create_pool(client.shm, fd, size);
	wl_buffer* buffer = wl_shm_pool_create_buffer(pool, 0, width, height,
		width * 4, WL_SHM_FORMAT_XRGB8888);
	wl_surface* surface = wl_compositor_create_surface(client.compositor);
	xdg_surface* xdgSurface = xdg_wm_base_get_xdg_surface(client.wmBase,
		surface);
	client.configured = false;
	xdg_surface_add_listener(xdgSurface, &kXdgSurfaceListener, &client);
	xdg_toplevel* toplevel = xdg_surface_get_toplevel(xdgSurface);
	xdg_toplevel_add_listener(toplevel, &kToplevelListener, &client);
	xdg_toplevel_set_title(toplevel, "Renga Wayland latency");
	wl_surface_commit(surface);
	dispatch_until(client, 10000000, &client.configured);
	xdg_surface_ack_configure(xdgSurface, client.configureSerial);
	std::vector<bigtime_t> times;
	for (int i = 0; i < 100; i++) {
		bigtime_t done = 0;
		wl_callback* callback = wl_surface_frame(surface);
		wl_callback_add_listener(callback, &kFrameListener, &done);
		wl_surface_attach(surface, buffer, 0, 0);
		wl_surface_damage(surface, 0, 0, width, height);
		bigtime_t start = system_time();
		wl_surface_commit(surface);
		bool got = false;
		while (!got && system_time() - start < 1000000) {
			dispatch_until(client, 5000, NULL);
			got = done != 0;
		}
		if (got)
			times.push_back(done - start);
	}
	std::sort(times.begin(), times.end());
	bigtime_t sum = 0;
	for (bigtime_t t : times)
		sum += t;
	if (!times.empty()) {
		printf("CE-INFO wayland frame_callback_latency: %d frames, mean %.1f "
			"ms, median %.1f ms, p95 %.1f ms\n", (int)times.size(),
			sum / 1000.0 / times.size(), times[times.size() / 2] / 1000.0,
			times[times.size() * 95 / 100] / 1000.0);
		fflush(stdout);
	}
	xdg_toplevel_destroy(toplevel);
	xdg_surface_destroy(xdgSurface);
	wl_surface_destroy(surface);
	wl_buffer_destroy(buffer);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_display_roundtrip(client.display);
}


// #pragma mark - Deskbar entries (batch 12)


static const uint32 kTestWaylandClients = 'Twcl';
	// the Deskbar's harness hook (src/apps/deskbar/BarApp.h)
static const char* kClientSignature
	= RENGA_WAYLAND_CLIENT_SIGNATURE_PREFIX "renga-wayland-test";


//!	The compositor's list; returns the entry of this client (or false).
static bool
compositor_client(BMessage& list, BMessage& entry)
{
	BMessenger compositor(kCompositorSignature);
	BMessage request(kMsgListWaylandClients);
	list.MakeEmpty();
	if (compositor.SendMessage(&request, &list, 5000000, 5000000) != B_OK
		|| list.what != kMsgWaylandClients)
		return false;
	for (int32 i = 0; list.FindMessage("client", i, &entry) == B_OK; i++) {
		if (strcmp(entry.GetString("app_id", ""), kAppId) == 0)
			return true;
	}
	return false;
}


/*!	The Deskbar's entry with kClientSignature: its windows, one string;
	"" when there is none. Waits up to \a seconds for \a present.
*/
static bool
deskbar_entry(bool present, int seconds, BString& windows, int32& count)
{
	BMessenger deskbar("application/x-vnd.Be-TSKB");
	for (int attempt = 0; attempt < seconds * 4; attempt++) {
		BMessage request(kTestWaylandClients);
		BMessage reply;
		windows = "";
		count = 0;
		bool found = false;
		if (deskbar.SendMessage(&request, &reply, 2000000, 2000000) == B_OK
			&& reply.what == B_REPLY) {
			BMessage entry;
			for (int32 i = 0; reply.FindMessage("entry", i, &entry) == B_OK;
					i++) {
				if (strcasecmp(entry.GetString("sig", ""), kClientSignature)
						!= 0)
					continue;
				found = true;
				const char* window;
				for (int32 j = 0; entry.FindString("window", j, &window)
						== B_OK; j++) {
					windows << (j > 0 ? ", " : "") << window;
					count++;
				}
			}
		}
		if (found == present)
			return true;
		snooze(250000);
	}
	return false;
}


static void
push_clients()
{
	BMessenger compositor(kCompositorSignature);
	BMessage push(kMsgListWaylandClients);
	push.AddBool("push", true);
	BMessage reply;
	compositor.SendMessage(&push, &reply, 2000000, 2000000);
}


// #pragma mark - window switcher (batch 13)


static const uint32 kTestSwitcher = 'Twsw';
static const uint32 kToggleSwitcherLinuxPrograms = 'DStW';
	// the Deskbar's harness hook and setting (src/apps/deskbar/BarApp.h)


/*!	The switcher's group with kClientSignature: its windows, one string.
	Waits up to \a seconds for it to be \a present.
*/
static bool
switcher_group(const char* deskbar, bool present, int seconds,
	BString& windows, int32& count, bool& wayland, bool& icon)
{
	BMessenger messenger(deskbar);
	for (int attempt = 0; attempt < seconds * 4; attempt++) {
		BMessage request(kTestSwitcher);
		BMessage reply;
		windows = "";
		count = 0;
		bool found = false;
		if (messenger.SendMessage(&request, &reply, 2000000, 2000000) == B_OK
			&& reply.what == B_REPLY) {
			BMessage group;
			for (int32 i = 0; reply.FindMessage("group", i, &group) == B_OK;
					i++) {
				if (strcasecmp(group.GetString("sig", ""), kClientSignature)
						!= 0)
					continue;
				found = true;
				wayland = group.GetBool("wayland", false);
				icon = group.GetBool("icon", false);
				const char* window;
				for (int32 j = 0; group.FindString("window", j, &window)
						== B_OK; j++) {
					windows << (j > 0 ? ", " : "") << window;
					count++;
				}
			}
		}
		if (found == present)
			return true;
		snooze(250000);
	}
	return false;
}


static void
set_switcher_setting(const char* deskbar, bool on)
{
	BMessage toggle(kToggleSwitcherLinuxPrograms);
	toggle.AddInt32("be:value", on ? B_CONTROL_ON : B_CONTROL_OFF);
	BMessenger(deskbar).SendMessage(&toggle);
}


static void
switcher_test(const char* deskbar, team_id compositor, int32 clientToken)
{
	BString windows;
	int32 count = 0;
	bool wayland = false;
	bool icon = false;
	bool listed = switcher_group(deskbar, true, 10, windows, count, wayland,
		icon);
	report("switcher_list", listed && wayland && icon && count == 1
			&& windows == "Renga Wayland test",
		"switcher group %s (wayland %d, icon %d); its windows (%d): %s",
		listed ? "found" : "not found in 10 s", (int)wayland, (int)icon,
		(int)count, windows.String());

	BMessage request(kTestSwitcher);
	request.AddString("activate", kClientSignature);
	BMessage reply;
	BMessenger(deskbar).SendMessage(&request, &reply, 5000000, 5000000);
	int32 activated = reply.GetInt32("client_token", -1);
	// the frontmost window of the compositor's team afterwards
	snooze(500000);
	int32 front = -1;
	int32 tokenCount = 0;
	int32* tokens = get_token_list(-1, &tokenCount);
	for (int32 i = 0; tokens != NULL && i < tokenCount && front < 0; i++) {
		client_window_info* info = get_window_info(tokens[i]);
		if (info != NULL && info->team == compositor
			&& !info->is_mini && info->show_hide_level <= 0)
			front = info->client_token;
		free(info);
	}
	free(tokens);
	report("switcher_activate", reply.GetBool("activated", false)
			&& activated == clientToken && front == clientToken,
		"switched to the window with client token %d (this program's: %d, "
		"activated %d); the compositor's front window now %d",
		(int)activated, (int)clientToken,
		(int)reply.GetBool("activated", false), (int)front);

	set_switcher_setting(deskbar, false);
	bool gone = switcher_group(deskbar, false, 10, windows, count, wayland,
		icon);
	set_switcher_setting(deskbar, true);
	bool back = switcher_group(deskbar, true, 10, windows, count, wayland,
		icon);
	report("switcher_switch", gone && back && count == 1,
		"setting off: group %s; on again: %s", gone ? "gone" : "still there",
		back ? "back" : "not back in 10 s");
}


static void
clients_test(Client& client)
{
	wl_display_roundtrip(client.display);
	BMessage list;
	BMessage entry;
	bool found = compositor_client(list, entry);
	team_id compositor = list.GetInt32("team", -1);
	int32 token = entry.GetInt32("token", -1);
	int32 tokens = 0;
	type_code type;
	entry.GetInfo("token", &type, &tokens);
	// the token is the client token of the compositor's window with the
	// test window's title
	bool windowFound = false;
	int32 count = 0;
	int32* serverTokens = get_token_list(compositor, &count);
	for (int32 i = 0; i < count; i++) {
		client_window_info* info = get_window_info(serverTokens[i]);
		if (info == NULL)
			continue;
		if (info->client_token == token
			&& strcmp(info->name, "Renga Wayland test") == 0)
			windowFound = true;
		free(info);
	}
	free(serverTokens);
	int32 clientCount = 0;
	list.GetInfo("client", &type, &clientCount);
	report("clients_list", found && windowFound && tokens == 1
			&& entry.GetInt32("pid", -1) == getpid()
			&& strcmp(entry.GetString("signature", ""), kClientSignature)
				== 0
			&& strcmp(entry.GetString("name", ""), kAppId) == 0,
		"list %s (enabled %d, team %d, %d clients); this client: name "
		"\"%s\", signature %s, pid %d (mine %d), %d token(s), window with "
		"that token and the title %s",
		list.what == kMsgWaylandClients ? "answered" : "not answered",
		(int)list.GetBool("enabled", false), (int)compositor,
		(int)clientCount,
		entry.GetString("name", ""), entry.GetString("signature", ""),
		(int)entry.GetInt32("pid", -1), (int)getpid(), (int)tokens,
		windowFound ? "found" : "not found");

	// The renga-* images' first-login phase has no Deskbar (deskbar_test
	// starts it and quits it again): start it here too, and quit it at the
	// end if this test started it. It asks the compositor for the list
	// when it starts.
	static const char* kDeskbarSignature = "application/x-vnd.Be-TSKB";
	bool startedDeskbar = false;
	if (!be_roster->IsRunning(kDeskbarSignature)) {
		startedDeskbar = true;
		be_roster->Launch(kDeskbarSignature);
		for (int32 i = 0; i < 120
				&& !be_roster->IsRunning(kDeskbarSignature); i++) {
			snooze(250000);
		}
		snooze(2000000);
	}

	BString windows;
	int32 windowCount = 0;
	bool listed = deskbar_entry(true, 10, windows, windowCount);
	report("clients_deskbar", listed && windowCount == 1
			&& windows == "Renga Wayland test",
		"Deskbar entry %s; its windows (%d): %s",
		listed ? "found" : "not found in 10 s", (int)windowCount,
		windows.String());

	// the Renguin switch: off, then on again (the previous settings kept)
	// (find_directory(), as the compositor and linux-apps find it: the
	// harness's environment need not have HOME)
	BPath settingsDir;
	find_directory(B_USER_SETTINGS_DIRECTORY, &settingsDir, true);
	settingsDir.Append("Renguin");
	BString dir = settingsDir.Path();
	BString settingsPath = dir;
	settingsPath << "/settings";
	BString previous;
	bool hadSettings = false;
	if (FILE* file = fopen(settingsPath.String(), "r")) {
		char buffer[4096];
		size_t length = fread(buffer, 1, sizeof(buffer) - 1, file);
		buffer[length] = '\0';
		previous = buffer;
		hadSettings = true;
		fclose(file);
	}
	mkdir(dir.String(), 0755);
	if (FILE* file = fopen(settingsPath.String(), "w")) {
		fprintf(file, "%s\n%s false\n", previous.String(),
			RENGA_WAYLAND_CLIENTS_SWITCH);
		fclose(file);
	}
	push_clients();
	bool gone = deskbar_entry(false, 10, windows, windowCount);
	BMessage offList;
	BMessage offEntry;
	bool offFound = compositor_client(offList, offEntry);
	bool offEnabled = offList.GetBool("enabled", true);

	if (hadSettings) {
		if (FILE* file = fopen(settingsPath.String(), "w")) {
			fputs(previous.String(), file);
			fclose(file);
		}
	} else
		unlink(settingsPath.String());
	push_clients();
	bool back = deskbar_entry(true, 10, windows, windowCount);
	report("clients_switch", gone && !offFound && !offEnabled && back,
		"switched off: entry %s, compositor lists it %s (enabled %d); on "
		"again: entry %s", gone ? "gone" : "still there",
		offFound ? "yes" : "no", (int)offEnabled,
		back ? "back" : "not back in 10 s");

	switcher_test(kDeskbarSignature, compositor, token);

	if (startedDeskbar) {
		BMessenger(kDeskbarSignature).SendMessage(B_QUIT_REQUESTED);
		for (int32 i = 0; i < 40 && be_roster->IsRunning(kDeskbarSignature);
				i++) {
			snooze(250000);
		}
	}
}


// #pragma mark - clipboard


static const char* kToNative = "renga-wayland-to-native";
static const char* kFromNative = "renga-native-to-wayland";


static void
source_target(void*, wl_data_source*, const char*)
{
}


static void
source_send(void*, wl_data_source*, const char* mimeType, int32_t fd)
{
	write(fd, kToNative, strlen(kToNative));
	close(fd);
}


static void
source_cancelled(void*, wl_data_source* source)
{
}


static void
source_dnd_drop_performed(void*, wl_data_source*)
{
}


static void
source_dnd_finished(void*, wl_data_source*)
{
}


static void
source_action(void*, wl_data_source*, uint32_t)
{
}


// libwayland aborts on an event whose listener slot is NULL: all are set.
static const wl_data_source_listener kSourceListener = {
	source_target, source_send, source_cancelled, source_dnd_drop_performed,
	source_dnd_finished, source_action
};


static void
offer_offer(void* data, wl_data_offer* offer, const char* mimeType)
{
	Client* client = (Client*)data;
	if (offer == client->pendingOffer)
		client->pendingTypes.push_back(mimeType);
}


static void
offer_source_actions(void*, wl_data_offer*, uint32_t)
{
}


static void
offer_action(void*, wl_data_offer*, uint32_t)
{
}


static const wl_data_offer_listener kOfferListener = {
	offer_offer, offer_source_actions, offer_action
};


static void
device_data_offer(void* data, wl_data_device*, wl_data_offer* offer)
{
	Client* client = (Client*)data;
	client->pendingOffer = offer;
	client->pendingTypes.clear();
	wl_data_offer_add_listener(offer, &kOfferListener, client);
}


static void
device_enter(void*, wl_data_device*, uint32_t, wl_surface*, wl_fixed_t,
	wl_fixed_t, wl_data_offer*)
{
}


static void
device_leave(void*, wl_data_device*)
{
}


static void
device_motion(void*, wl_data_device*, uint32_t, wl_fixed_t, wl_fixed_t)
{
}


static void
device_drop(void*, wl_data_device*)
{
}


static void
device_selection(void* data, wl_data_device*, wl_data_offer* offer)
{
	Client* client = (Client*)data;
	client->selection = offer;
	client->selectionTypes = offer == client->pendingOffer
		? client->pendingTypes : std::vector<std::string>();
	client->selections++;
}


static const wl_data_device_listener kDeviceListener = {
	device_data_offer, device_enter, device_leave, device_motion, device_drop,
	device_selection
};


static std::string
native_clipboard_text()
{
	std::string text;
	if (!be_clipboard->Lock())
		return text;
	BMessage* data = be_clipboard->Data();
	const void* bytes;
	ssize_t length;
	if (data != NULL && data->FindData("text/plain", B_MIME_TYPE, &bytes,
			&length) == B_OK) {
		text.assign((const char*)bytes, length);
	}
	be_clipboard->Unlock();
	return text;
}


static void
clipboard_test(Client& client)
{
	if (client.dataDeviceManager == NULL || client.seat == NULL) {
		report("clipboard_to_native", false, "no data device manager or seat");
		report("clipboard_from_native", false, "no data device manager or "
			"seat");
		return;
	}
	wl_data_device* device = wl_data_device_manager_get_data_device(
		client.dataDeviceManager, client.seat);
	wl_data_device_add_listener(device, &kDeviceListener, &client);
	wl_display_roundtrip(client.display);

	// Wayland to native.
	wl_data_source* source = wl_data_device_manager_create_data_source(
		client.dataDeviceManager);
	wl_data_source_add_listener(source, &kSourceListener, &client);
	wl_data_source_offer(source, "text/plain;charset=utf-8");
	wl_data_device_set_selection(device, source, 0);
	std::string text;
	for (int attempt = 0; attempt < 40; attempt++) {
		dispatch_until(client, 100000, NULL);
		text = native_clipboard_text();
		if (text == kToNative)
			break;
	}
	report("clipboard_to_native", text == kToNative,
		"system clipboard text/plain: [%s]", text.c_str());

	// Native to Wayland.
	int selectionsBefore = client.selections;
	if (be_clipboard->Lock()) {
		be_clipboard->Clear();
		be_clipboard->Data()->AddData("text/plain", B_MIME_TYPE, kFromNative,
			strlen(kFromNative));
		be_clipboard->Commit();
		be_clipboard->Unlock();
	}
	for (int attempt = 0; attempt < 40
			&& client.selections == selectionsBefore; attempt++) {
		dispatch_until(client, 100000, NULL);
	}
	std::string received;
	std::string types;
	for (const std::string& type : client.selectionTypes)
		types += type + " ";
	if (client.selections != selectionsBefore && client.selection != NULL) {
		const char* type = "text/plain;charset=utf-8";
		for (const std::string& offered : client.selectionTypes) {
			if (offered == "text/plain")
				type = "text/plain";
		}
		int pipeFDs[2];
		if (pipe(pipeFDs) == 0) {
			wl_data_offer_receive(client.selection, type, pipeFDs[1]);
			close(pipeFDs[1]);
			wl_display_flush(client.display);
			char buffer[256];
			bigtime_t end = system_time() + 5000000;
			while (system_time() < end) {
				dispatch_until(client, 20000, NULL);
				struct pollfd pollFD = { pipeFDs[0], POLLIN, 0 };
				if (poll(&pollFD, 1, 20) <= 0)
					continue;
				ssize_t bytes = read(pipeFDs[0], buffer, sizeof(buffer));
				if (bytes <= 0)
					break;
				received.append(buffer, bytes);
			}
			close(pipeFDs[0]);
		}
	}
	report("clipboard_from_native", received == kFromNative,
		"%d new selection(s), types [%s], read [%s]",
		client.selections - selectionsBefore, types.c_str(),
		received.c_str());
}


static const char* kLinuxClient
	= "/boot/system/non-packaged/compat/linux/opt/renguin-tests/wlclient-musl";


static void
linux_client_test()
{
	if (access(kLinuxClient, X_OK) != 0) {
		printf("CE-INFO wayland: no Linux root with the Linux client on "
			"this image; linux_client not checked\n");
		return;
	}
	std::string command = std::string("timeout 60 ") + kLinuxClient
		+ " 8 2>&1";
	FILE* pipe = popen(command.c_str(), "r");
	if (pipe == NULL) {
		report("linux_client", false, "popen: %s", strerror(errno));
		return;
	}

	std::string lines;
	bool window = false, selection = false;
	int32 found = 0;
	std::string clipboard;
	char line[256];
	while (fgets(line, sizeof(line), pipe) != NULL) {
		lines += line;
		if (strncmp(line, "window ok", 9) == 0) {
			window = true;
			for (int attempt = 0; attempt < 20; attempt++) {
				snooze(250000);
				found = count_pixels(0x12, 0x5e, 0x9a);
				if (found >= 200 * 120 * 9 / 10)
					break;
			}
			printf("CE-HOST screenshot wayland_linux_window\n");
			fflush(stdout);
		} else if (strncmp(line, "selection set", 13) == 0) {
			selection = true;
			for (int attempt = 0; attempt < 40; attempt++) {
				snooze(100000);
				clipboard = native_clipboard_text();
				if (clipboard == "renga-linux-wayland")
					break;
			}
		}
	}
	int status = pclose(pipe);
	for (char& c : lines) {
		if (c == '\n')
			c = '|';
	}
	report("linux_client", window && found >= 200 * 120 * 9 / 10
			&& lines.find("ok|", lines.size() >= 3 ? lines.size() - 3 : 0)
				!= std::string::npos,
		"output [%s] exit %d, %d of %d pixels of its colour on the screen",
		lines.c_str(), WEXITSTATUS(status), (int)found, 200 * 120);
	report("linux_clipboard", selection && clipboard == "renga-linux-wayland",
		"system clipboard text/plain: [%s]", clipboard.c_str());
}



/*!	Batch 14, Steam groundwork (roadmap F-27): a 64-bit Linux game on the
	Debian root's glibc and SDL2 (renguin's debian/sdl-game.c), started
	outside any Steam client through Renguin's chroot(), in a window on the
	compositor: SDL's Wayland driver, its renderer on EGL and GLES through
	Mesa's llvmpipe (the Debian root's gl layer: renga-* images). Its
	background colour must cover the window on the screen while it plays.
*/
static const char* kDebianRoot
	= "/boot/system/non-packaged/compat/linux-roots/debian";


static void
linux_sdl_window_test()
{
	std::string game = std::string(kDebianRoot) + "/opt/renguin-tests/sdl-game";
	std::string gl = std::string(kDebianRoot) + "/opt/renguin-tests/gl-check";
	if (access(game.c_str(), X_OK) != 0 || access(gl.c_str(), X_OK) != 0) {
		// only Renga images (their Renga repository) have the gl layer
		if (access("/boot/system/settings/package-repositories/Renga", F_OK)
				== 0) {
			report("linux_sdl_window", false, "a Renga image without the "
				"Debian root's gl layer (%s or %s missing)", game.c_str(),
				gl.c_str());
		} else {
			printf("CE-INFO wayland: a minimum image: no Debian gl layer "
				"(renga-* images only); linux_sdl_window not checked\n");
			fflush(stdout);
		}
		return;
	}
	// LIBGL_ALWAYS_SOFTWARE: Mesa's Wayland platform goes straight to
	// swrast on wl_shm (there is no render node); EGL's warnings go to the
	// report's stderr.
	std::string command = std::string("LIBGL_ALWAYS_SOFTWARE=1 "
		"EGL_LOG_LEVEL=warning timeout 90 "
		"/boot/system/non-packaged/compat/linux/bin/busybox chroot ")
		+ kDebianRoot + " /opt/renguin-tests/sdl-game window 10 "
		"2>/tmp/rg-sdl-window.err";
	FILE* pipe = popen(command.c_str(), "r");
	if (pipe == NULL) {
		report("linux_sdl_window", false, "popen: %s", strerror(errno));
		return;
	}
	const int32 kArea = 320 * 200;
	std::string lines;
	int32 found = 0;
	char line[256];
	while (fgets(line, sizeof(line), pipe) != NULL) {
		lines += line;
		if (strncmp(line, "window ok", 9) == 0) {
			for (int attempt = 0; attempt < 20; attempt++) {
				snooze(250000);
				found = count_pixels(0x8f, 0x9d, 0x2a);
				if (found >= kArea * 9 / 10)
					break;
			}
			printf("CE-HOST screenshot wayland_linux_sdl_window\n");
			fflush(stdout);
		}
	}
	int status = pclose(pipe);
	std::string errors;
	FILE* file = fopen("/tmp/rg-sdl-window.err", "r");
	if (file != NULL) {
		char buffer[4096];
		size_t length;
		while ((length = fread(buffer, 1, sizeof(buffer), file)) > 0)
			errors.append(buffer, length);
		fclose(file);
	}
	unlink("/tmp/rg-sdl-window.err");
	for (char& c : lines) {
		if (c == '\n')
			c = '|';
	}
	// the game says how many frames it drew in its 10 s (about 300 at
	// 30 per second in QEMU); fewer than 100 is a stalled game
	int frames = 0;
	size_t framesAt = errors.rfind("sdl-game: ");
	while (framesAt != std::string::npos) {
		if (sscanf(errors.c_str() + framesAt, "sdl-game: %d frames", &frames)
				== 1)
			break;
		framesAt = framesAt == 0 ? std::string::npos
			: errors.rfind("sdl-game: ", framesAt - 1);
	}
	// the report shows the end of what it said
	if (errors.size() > 600)
		errors = "..." + errors.substr(errors.size() - 600);
	for (char& c : errors) {
		if (c == '\n')
			c = '|';
	}
	report("linux_sdl_window", lines == "window ok|ok|"
			&& WIFEXITED(status) && WEXITSTATUS(status) == 0 && frames >= 100
			&& found >= kArea * 9 / 10,
		"output [%s] exit %d, %d frames (want 100), %d of %d pixels of its "
		"colour on the screen, stderr [%s]", lines.c_str(),
		WIFEXITED(status) ? WEXITSTATUS(status) : -1, frames, (int)found,
		kArea, errors.c_str());
}


static const char* kChromium
	= "/boot/system/non-packaged/compat/linux/usr/lib/chromium/chromium";


//! Whether the compositor has a window whose title contains \a text.
static bool
compositor_window_with(const char* text)
{
	team_id team = be_roster->TeamFor("application/x-vnd.Renga-WaylandCompositor");
	int32 count = 0;
	int32* tokens = get_token_list(team, &count);
	bool found = false;
	for (int32 i = 0; tokens != NULL && i < count && !found; i++) {
		client_window_info* info = get_window_info(tokens[i]);
		if (info == NULL)
			continue;
		found = strstr(info->name, text) != NULL && !info->is_mini;
		free(info);
	}
	free(tokens);
	return found;
}


/*!	Linux Chrome under Renguin on the compositor (images built with
	ce-test.py --linux-chromium): Alpine's chromium with Ozone's Wayland
	platform and software rendering opens the test page in a window, which
	the compositor shows with the page's title.
*/
static void
chrome_window_test()
{
	if (access(kChromium, X_OK) != 0) {
		printf("CE-INFO wayland: no Chromium in the Linux root; "
			"chrome_window not checked\n");
		return;
	}
	// The Linux shell records its PID (= the team, which exec() keeps for
	// Chromium) before it becomes Chromium, so that it can be ended here.
	system("rm -rf /tmp/rg-chrome-wl /tmp/rg-chrome-wl.pid; "
		"(timeout 75 /bin/linux /bin/sh -c 'echo $$ > /tmp/rg-chrome-wl.pid; "
		"exec /usr/lib/chromium/chromium --ozone-platform=wayland "
		"--no-sandbox --no-zygote --single-process --in-process-gpu "
		"--disable-gpu --no-first-run --user-data-dir=/tmp/rg-chrome-wl "
		"file:///opt/renguin-data/chrome/index.html' "
		"> /tmp/rg-chrome-wl.log 2>&1 &)");
	bigtime_t start = system_time();
	bool found = false;
	while (!found && system_time() - start < 70000000) {
		snooze(1000000);
		found = compositor_window_with("Renguin Chromium test");
	}
	if (found) {
		snooze(3000000);
		printf("CE-HOST screenshot wayland_chrome_window\n");
		fflush(stdout);
		snooze(1000000);
	}
	report("chrome_window", found, "window \"Renguin Chromium test\" %s "
		"after %.0f s", found ? "shown" : "not shown",
		(system_time() - start) / 1000000.0);
	if (!found) {
		FILE* log = popen("grep -v -E 'dbus|udev' /tmp/rg-chrome-wl.log "
			"| tail -n 8 | cut -c 1-200", "r");
		char line[256];
		while (log != NULL && fgets(line, sizeof(line), log) != NULL)
			printf("CE-INFO wayland chrome: %s", line);
		if (log != NULL)
			pclose(log);
	}
	// end Chromium (and with it its Wayland connection) before the next
	// checks, which stop and start the compositor
	FILE* pidFile = fopen("/tmp/rg-chrome-wl.pid", "r");
	int pid = -1;
	if (pidFile != NULL) {
		if (fscanf(pidFile, "%d", &pid) != 1)
			pid = -1;
		fclose(pidFile);
	}
	if (pid > 0) {
		kill_team(pid);
		for (int i = 0; i < 50; i++) {
			team_info info;
			if (get_team_info(pid, &info) != B_OK)
				break;
			snooze(100000);
		}
	}
	snooze(1000000);
}


static const char* kScreen = "/boot/system/preferences/Screen";


static bool
wait_for(bool (*condition)(const char*), const char* argument, int seconds)
{
	for (int i = 0; i < seconds * 10; i++) {
		if (condition(argument))
			return true;
		snooze(100000);
	}
	return condition(argument);
}


static bool
compositor_stopped(const char*)
{
	return !be_roster->IsRunning(kCompositorSignature);
}


static bool
compositor_listening(const char* socketPath)
{
	return be_roster->IsRunning(kCompositorSignature)
		&& access(socketPath, F_OK) == 0;
}


static void
switch_test(const std::string& socketPath)
{
	if (access(kScreen, X_OK) != 0) {
		printf("CE-INFO wayland: no Screen preferences on this image; the "
			"switch is not checked\n");
		return;
	}
	std::string settings = std::string(getenv("HOME") != NULL
		? getenv("HOME") : "/boot/home") + "/config/settings/Renga/wayland";

	int status = system((std::string(kScreen) + " --wayland off").c_str());
	bool stopped = wait_for(compositor_stopped, NULL, 10);
	bool socketGone = access(socketPath.c_str(), F_OK) != 0;
	std::string text;
	FILE* file = fopen(settings.c_str(), "r");
	if (file != NULL) {
		char buffer[256];
		size_t bytes = fread(buffer, 1, sizeof(buffer) - 1, file);
		buffer[bytes] = '\0';
		text = buffer;
		fclose(file);
	}
	snooze(2000000);
		// a service the launch daemon still owned would be back by now
	bool stillStopped = !be_roster->IsRunning(kCompositorSignature);
	report("switch_off", status == 0 && stopped && stillStopped && socketGone
			&& text.find("disabled true") != std::string::npos,
		"exit %d, compositor %s%s, socket %s, settings %s", status,
		stopped ? "stopped" : "still running",
		stopped && !stillStopped ? " (but restarted)" : "",
		socketGone ? "gone" : "still there",
		text.find("disabled true") != std::string::npos ? "say disabled"
			: "do not say disabled");

	status = system((std::string(kScreen) + " --wayland on").c_str());
	bool listening = wait_for(compositor_listening, socketPath.c_str(), 15);
	bool connected = false;
	if (listening) {
		wl_display* display = wl_display_connect(NULL);
		if (display != NULL) {
			connected = wl_display_roundtrip(display) >= 0;
			wl_display_disconnect(display);
		}
	}
	report("switch_on", status == 0 && listening && connected,
		"exit %d, compositor %s, connect %s", status,
		listening ? "listening again" : "not back",
		connected ? "works" : "fails");

	// The switch in its window, for the screenshot.
	// Control Panel audit piece 9: "--legacy", as a plain start opens the
	// Control Panel's Displays page, which no longer has the switch
	entry_ref ref;
	const char* legacy[] = { "--legacy", NULL };
	if (get_ref_for_path(kScreen, &ref) == B_OK
		&& be_roster->Launch(&ref, 1, legacy) == B_OK) {
		snooze(3000000);
		printf("CE-HOST screenshot wayland_switch\n");
		fflush(stdout);
		snooze(1000000);
		BMessenger("application/x-vnd.Haiku-Screen")
			.SendMessage(B_QUIT_REQUESTED);
	}
}


// #pragma mark -


/*!	The package renga_wayland (ports build against it): this test links its
	shared client library, and the development files are installed.
*/
static void
package_test()
{
	bool linked = false;
	char linkedPath[B_PATH_NAME_LENGTH] = "-";
	image_info info;
	int32 cookie = 0;
	while (get_next_image_info(B_CURRENT_TEAM, &cookie, &info) == B_OK) {
		if (strstr(info.name, "libwayland-client-renga.so") != NULL) {
			linked = strncmp(info.name, "/boot/system/lib/", 17) == 0;
			strlcpy(linkedPath, info.name, sizeof(linkedPath));
		}
	}
	report("package_library", linked, "loaded %s", linkedPath);

	const char* files[] = {
		"/boot/system/lib/libwayland-server-renga.so.0",
		"/boot/system/develop/lib/libwayland-client-renga.so",
		"/boot/system/develop/lib/libwayland-server-renga.so",
		"/boot/system/develop/headers/renga_wayland/wayland-client.h",
		"/boot/system/develop/headers/renga_wayland/wayland-client-protocol.h",
		"/boot/system/develop/headers/renga_wayland/wayland-server.h",
		"/boot/system/develop/headers/renga_wayland/wayland-server-protocol.h",
		"/boot/system/develop/headers/renga_wayland/wayland-util.h",
		"/boot/system/develop/headers/renga_wayland/wayland-version.h",
		"/boot/system/develop/lib/pkgconfig/wayland-client-renga.pc",
		"/boot/system/develop/lib/pkgconfig/wayland-server-renga.pc",
		"/boot/system/data/renga_wayland/pkgconfig/wayland-client.pc",
		"/boot/system/data/renga_wayland/pkgconfig/wayland-server.pc",
		"/boot/system/data/renga_wayland/protocols/wayland.xml",
		NULL
	};
	std::string missing;
	int present = 0;
	for (int i = 0; files[i] != NULL; i++) {
		struct stat st;
		if (stat(files[i], &st) == 0 && S_ISREG(st.st_mode))
			present++;
		else
			missing += std::string(files[i]) + " ";
	}
	report("package_files", missing.empty(), "%d present%s%s", present,
		missing.empty() ? "" : "; missing: ", missing.c_str());

	// The .pc file under the usual name points at Renga's library.
	FILE* file = fopen("/boot/system/data/renga_wayland/pkgconfig/"
		"wayland-client.pc", "r");
	bool pcOK = false;
	char line[256];
	while (file != NULL && fgets(line, sizeof(line), file) != NULL) {
		if (strncmp(line, "Libs:", 5) == 0
			&& strstr(line, "-lwayland-client-renga") != NULL)
			pcOK = true;
	}
	if (file != NULL)
		fclose(file);
	report("package_pkgconfig", pcOK, "wayland-client.pc Libs: "
		"-lwayland-client-renga %s", pcOK ? "found" : "missing");
}


/*!	fix/xdg-runtime-private: the runtime directory, which holds the
	compositor's socket and the session bus (also the system bus), is the
	user's own: /boot/system/var/run/user/<uid>, not under the shared /tmp
	(a Flatpak application granted /tmp would reach it), a directory and no
	link, owned by the user, mode 0700. Another uid cannot connect to
	either socket.
*/
static void
runtime_private_test()
{
	const char* runtime = getenv("XDG_RUNTIME_DIR");
	std::string expected = runtime_dir_default();
	struct stat st;
	bool own = runtime != NULL && expected == runtime
		&& lstat(runtime, &st) == 0 && S_ISDIR(st.st_mode)
		&& st.st_uid == getuid() && (st.st_mode & 0777) == 0700;
	char modeText[16] = "none";
	if (runtime != NULL && lstat(runtime, &st) == 0) {
		snprintf(modeText, sizeof(modeText), "%o uid %d",
			(unsigned)(st.st_mode & 07777), (int)st.st_uid);
	}

	// another uid: a child that gives up the user's ids
	std::string wayland = std::string(runtime != NULL ? runtime : "")
		+ "/wayland-0";
	std::string bus = std::string(runtime != NULL ? runtime : "") + "/bus";
	int pipeFDs[2];
	int results[2] = { -1, -1 };
	int childStatus = -1;
	if (pipe(pipeFDs) == 0) {
		pid_t child = fork();
		if (child == 0) {
			close(pipeFDs[0]);
			int answers[2] = { 0, 0 };
			if (setgid(1001) != 0 || setuid(1001) != 0) {
				answers[0] = answers[1] = 1;		// not tried
			} else {
				const std::string* paths[2] = { &wayland, &bus };
				for (int i = 0; i < 2; i++) {
					int fd = socket(AF_UNIX, SOCK_STREAM, 0);
					struct sockaddr_un address;
					memset(&address, 0, sizeof(address));
					address.sun_family = AF_UNIX;
					strlcpy(address.sun_path, paths[i]->c_str(),
						sizeof(address.sun_path));
					answers[i] = connect(fd, (struct sockaddr*)&address,
						sizeof(address)) == 0 ? 0 : errno;
					close(fd);
				}
			}
			write(pipeFDs[1], answers, sizeof(answers));
			_exit(0);
		}
		close(pipeFDs[1]);
		if (child > 0) {
			read(pipeFDs[0], results, sizeof(results));
			waitpid(child, &childStatus, 0);
		}
		close(pipeFDs[0]);
	}
	// (Haiku's errno values are negative: EACCES is B_PERMISSION_DENIED)
	bool refused = results[0] == EACCES && results[1] == EACCES;
	report("runtime_private", own && refused,
		"XDG_RUNTIME_DIR %s (want %s), mode %s; uid 1001 connecting: "
		"wayland-0 %s, bus %s (answers %d %d, child status %#x)",
		runtime != NULL ? runtime : "(unset)",
		expected.c_str(), modeText,
		results[0] == 0 ? "connected" : results[0] == 1 || results[0] == -1
			? "not tried" : strerror(results[0]),
		results[1] == 0 ? "connected" : results[1] == 1 || results[1] == -1
			? "not tried" : strerror(results[1]), results[0], results[1],
		childStatus);
}


/*!	Review of PR #121: RuntimeDirectory.h's check on directories of its
	own, under a temporary one: the user's 0700 is taken; the user's 0755
	is taken and made 0700; the user's 0777 (writable by others, who may
	have put anything in it) is refused; a link, and another uid's, are
	refused.
*/
static void
runtime_checks_test()
{
	char base[] = "/tmp/rg-runtime-XXXXXX";
	if (mkdtemp(base) == NULL) {
		report("runtime_checks", false, "mkdtemp: %s", strerror(errno));
		return;
	}
	std::string own = std::string(base) + "/own";
	std::string wide = std::string(base) + "/wide";
	std::string writable = std::string(base) + "/writable";
	std::string link = std::string(base) + "/link";
	std::string other = std::string(base) + "/other";
	mkdir(own.c_str(), 0700);
	mkdir(wide.c_str(), 0700);
	chmod(wide.c_str(), 0755);
	mkdir(writable.c_str(), 0700);
	chmod(writable.c_str(), 0777);
	symlink(own.c_str(), link.c_str());
	mkdir(other.c_str(), 0700);
	chown(other.c_str(), 1001, 1001);
	status_t ownStatus = check_runtime_directory(own.c_str());
	status_t wideStatus = check_runtime_directory(wide.c_str());
	struct stat st;
	int wideMode = stat(wide.c_str(), &st) == 0 ? (int)(st.st_mode & 0777)
		: -1;
	status_t writableStatus = check_runtime_directory(writable.c_str());
	status_t linkStatus = check_runtime_directory(link.c_str());
	status_t otherStatus = check_runtime_directory(other.c_str());
	unlink(link.c_str());
	rmdir(own.c_str());
	rmdir(wide.c_str());
	rmdir(writable.c_str());
	rmdir(other.c_str());
	rmdir(base);
	report("runtime_checks", ownStatus == B_OK && wideStatus == B_OK
			&& wideMode == 0700 && writableStatus == B_NOT_ALLOWED
			&& linkStatus == B_NOT_ALLOWED && otherStatus == B_NOT_ALLOWED,
		"own 0700 %s; own 0755 %s (now %o); own 0777 %s; link %s; uid 1001's "
		"%s", strerror(ownStatus), strerror(wideStatus), wideMode,
		strerror(writableStatus), strerror(linkStatus),
		strerror(otherStatus));
}


// #pragma mark - batch 18 (R12): Xwayland


//! Whether a team whose arguments start with \a name runs
static bool
team_running(const char* name)
{
	team_info info;
	int32 cookie = 0;
	while (get_next_team_info(&cookie, &info) == B_OK) {
		const char* base = strrchr(info.args, '/');
		base = base != NULL ? base + 1 : info.args;
		if (strncmp(base, name, strlen(name)) == 0)
			return true;
	}
	return false;
}


//! The MIT-MAGIC-COOKIE-1 of the first entry of the Xauthority file \a path
static std::string
read_cookie(const char* path)
{
	FILE* file = fopen(path, "rb");
	if (file == NULL)
		return "";
	unsigned char data[1024];
	size_t length = fread(data, 1, sizeof(data), file);
	fclose(file);
	size_t at = 2;		// family
	std::string fields[4];
	for (int i = 0; i < 4; i++) {
		if (at + 2 > length)
			return "";
		size_t size = (data[at] << 8) | data[at + 1];
		at += 2;
		if (at + size > length)
			return "";
		fields[i].assign((const char*)data + at, size);
		at += size;
	}
	return fields[2] == "MIT-MAGIC-COOKIE-1" ? fields[3] : "";
}


/*!	X11's connection setup on \a path, with \a cookie (none if empty):
	the reply's status (1 success, 0 refused, 2 authenticate; -errno
	without a connection) and, on success, the vendor string
*/
static int sConnectError = 0;
	// errno of x11_setup()'s connect() when it returns -1


static int
x11_setup(const char* path, const std::string& cookie, std::string* vendor,
	int* keepFD = NULL, std::string* setup = NULL)
{
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	struct sockaddr_un address;
	memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	strlcpy(address.sun_path, path, sizeof(address.sun_path));
	if (connect(fd, (struct sockaddr*)&address, sizeof(address)) != 0) {
		sConnectError = errno;
		close(fd);
		return -1;
	}
	static const char kName[] = "MIT-MAGIC-COOKIE-1";
	std::string request(12, '\0');
	request[0] = 'l';					// little-endian
	request[2] = 11;					// protocol 11.0
	uint16 nameLength = cookie.empty() ? 0 : sizeof(kName) - 1;
	uint16 dataLength = cookie.size();
	request[6] = nameLength & 0xff;
	request[7] = nameLength >> 8;
	request[8] = dataLength & 0xff;
	request[9] = dataLength >> 8;
	if (nameLength > 0) {
		request.append(kName, nameLength);
		request.append((4 - nameLength % 4) % 4, '\0');
		request.append(cookie);
		request.append((4 - dataLength % 4) % 4, '\0');
	}
	if (write(fd, request.data(), request.size()) != (ssize_t)request.size()) {
		close(fd);
		return -EIO;
	}
	unsigned char header[8];
	size_t got = 0;
	// at most 30 s: Xwayland is started for this very connection
	struct timeval timeout = { 30, 0 };
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
	while (got < sizeof(header)) {
		ssize_t bytes = read(fd, header + got, sizeof(header) - got);
		if (bytes <= 0) {
			close(fd);
			return -ETIMEDOUT;
		}
		got += bytes;
	}
	size_t rest = (header[6] | (header[7] << 8)) * 4;
	std::string body(rest, '\0');
	got = 0;
	while (got < rest) {
		ssize_t bytes = read(fd, &body[got], rest - got);
		if (bytes <= 0)
			break;
		got += bytes;
	}
	if (keepFD != NULL && header[0] == 1)
		*keepFD = fd;
	else
		close(fd);
	if (setup != NULL)
		*setup = body;
	if (header[0] == 1 && vendor != NULL && body.size() >= 32) {
		size_t vendorLength = (unsigned char)body[16]
			| ((unsigned char)body[17] << 8);
		if (32 + vendorLength <= body.size())
			*vendor = body.substr(32, vendorLength);
	}
	return header[0];
}


static uint32
le32(const std::string& data, size_t at)
{
	if (at + 4 > data.size())
		return 0;
	const unsigned char* bytes = (const unsigned char*)data.data() + at;
	return bytes[0] | (bytes[1] << 8) | (bytes[2] << 16)
		| ((uint32)bytes[3] << 24);
}


static void
put32(std::string& request, uint32 value)
{
	for (int i = 0; i < 4; i++)
		request += (char)((value >> (8 * i)) & 0xff);
}


static void
put16le(std::string& request, uint16 value)
{
	request += (char)(value & 0xff);
	request += (char)(value >> 8);
}


/*!	Sends \a request and reads its reply (events before it are skipped):
	the 32-byte header in \a reply, the rest in \a data. False on an X
	error (described in \a error) or a lost connection.
*/
static bool
x11_request(int fd, const std::string& request, unsigned char* reply,
	std::string& data, std::string& error)
{
	if (write(fd, request.data(), request.size())
			!= (ssize_t)request.size()) {
		error = "write failed";
		return false;
	}
	for (int i = 0; i < 64; i++) {
		size_t got = 0;
		while (got < 32) {
			ssize_t bytes = read(fd, reply + got, 32 - got);
			if (bytes <= 0) {
				error = "no reply";
				return false;
			}
			got += bytes;
		}
		if (reply[0] == 0) {
			char text[64];
			snprintf(text, sizeof(text), "X error %u (request %u)", reply[1],
				reply[10]);
			error = text;
			return false;
		}
		if (reply[0] != 1)
			continue;
		uint32 words = reply[4] | (reply[5] << 8) | (reply[6] << 16)
			| ((uint32)reply[7] << 24);
		data.assign(words * 4, '\0');
		got = 0;
		while (got < data.size()) {
			ssize_t bytes = read(fd, &data[got], data.size() - got);
			if (bytes <= 0)
				break;
			got += bytes;
		}
		return true;
	}
	error = "no reply among the events";
	return false;
}


//! One pixel of \a drawable by GetImage (ZPixmap), or -1 (and \a error)
static int64
x11_pixel(int fd, uint32 drawable, int x, int y, std::string& error)
{
	std::string request;
	request += (char)73;				// GetImage
	request += (char)2;					// ZPixmap
	put16le(request, 5);
	put32(request, drawable);
	put16le(request, x);
	put16le(request, y);
	put16le(request, 1);
	put16le(request, 1);
	put32(request, 0xffffffff);
	unsigned char reply[32];
	std::string data;
	if (!x11_request(fd, request, reply, data, error))
		return -1;
	if (data.size() < 4) {
		error = "empty image";
		return -1;
	}
	return le32(data, 0) & 0xffffff;
}


//! "<width>x<height>+<x>+<y>" of \a drawable (GetGeometry), or the error
static std::string
x11_geometry(int fd, uint32 drawable)
{
	std::string request;
	request += (char)14;				// GetGeometry
	request += (char)0;
	put16le(request, 2);
	put32(request, drawable);
	unsigned char reply[32];
	std::string data, error;
	if (!x11_request(fd, request, reply, data, error))
		return error;
	char text[64];
	snprintf(text, sizeof(text), "%ux%u%+d%+d", reply[16] | (reply[17] << 8),
		reply[18] | (reply[19] << 8), (int16)(reply[12] | (reply[13] << 8)),
		(int16)(reply[14] | (reply[15] << 8)));
	return text;
}


//! The map state of \a window (0 unmapped, 1 unviewable, 2 viewable), or -1
static int
x11_map_state(int fd, uint32 window, std::string& error)
{
	std::string request;
	request += (char)3;					// GetWindowAttributes
	request += (char)0;
	put16le(request, 2);
	put32(request, window);
	unsigned char reply[32];
	std::string data;
	if (!x11_request(fd, request, reply, data, error))
		return -1;
	return reply[26];
}


/*!	A real X11 client on Xwayland: a window (background 0x123456) is
	created and mapped, a 40x40 rectangle (0x65a0c8) drawn into it, and
	both colours read back with GetImage; the same in a pixmap. The
	root's children are redirected first (Composite, manual) as R12b's
	window manager will: rootless Xwayland gives a window its pixmap and
	its Wayland surface only then. The connection's setup alone
	shows that Xwayland started with its Wayland connection and a keymap
	(xkbcomp and xkeyboard_config): it ends at once without them.
	Showing the window on screen needs the X window manager (R12b).
*/
static void
xwayland_draw_test(const std::string& socketPath, const std::string& cookie)
{
	int fd = -1;
	std::string setup;
	int status = x11_setup(socketPath.c_str(), cookie, NULL, &fd, &setup);
	if (status != 1 || fd < 0) {
		report("xwayland_draw", false, "setup with the cookie: status %d",
			status);
		return;
	}
	uint32 idBase = le32(setup, 4);
	size_t vendorLength = setup.size() >= 18
		? ((unsigned char)setup[16] | ((unsigned char)setup[17] << 8)) : 0;
	size_t formats = setup.size() >= 22 ? (unsigned char)setup[21] : 0;
	size_t screen = 32 + ((vendorLength + 3) & ~(size_t)3) + 8 * formats;
	uint32 root = le32(setup, screen);
	uint32 window = idBase | 1;
	uint32 gc = idBase | 2;

	// Rootless Xwayland gives a top-level window its own pixmap and a
	// Wayland surface once it is redirected (Composite, manual): the
	// compositor's X window manager (R12b) does that for every window.
	std::string request;
	static const char kComposite[] = "Composite";
	request += (char)98;				// QueryExtension
	request += (char)0;
	put16le(request, 2 + (sizeof(kComposite) - 1 + 3) / 4);
	put16le(request, sizeof(kComposite) - 1);
	put16le(request, 0);
	request.append(kComposite, sizeof(kComposite) - 1);
	request.append((4 - (sizeof(kComposite) - 1) % 4) % 4, '\0');
	unsigned char reply[32];
	std::string data, compositeError;
	uint8 composite = 0;
	if (x11_request(fd, request, reply, data, compositeError) && reply[8] != 0)
		composite = reply[9];
	request.clear();
	if (composite != 0) {
		request += (char)composite;		// CompositeQueryVersion
		request += (char)0;
		put16le(request, 3);
		put32(request, 0);
		put32(request, 4);
		x11_request(fd, request, reply, data, compositeError);
		request.clear();
	}

	request += (char)1;					// CreateWindow
	request += (char)0;					// depth: CopyFromParent
	put16le(request, 9);
	put32(request, window);
	put32(request, root);
	put16le(request, 50);
	put16le(request, 50);
	put16le(request, 200);
	put16le(request, 150);
	put16le(request, 0);
	put16le(request, 1);				// InputOutput
	put32(request, 0);					// visual: CopyFromParent
	put32(request, 0x2);				// BackPixel
	put32(request, 0x123456);
	request += (char)8;					// MapWindow
	request += (char)0;
	put16le(request, 2);
	put32(request, window);
	request += (char)55;				// CreateGC
	request += (char)0;
	put16le(request, 5);
	put32(request, gc);
	put32(request, window);
	put32(request, 0x4);				// Foreground
	put32(request, 0x65a0c8);
	bool written = write(fd, request.data(), request.size())
		== (ssize_t)request.size();

	// the same rectangle in a pixmap of the root's depth
	uint8 depth = screen + 38 < setup.size() ? (uint8)setup[screen + 38] : 24;
	uint32 pixmap = idBase | 3;
	request.clear();
	request += (char)53;				// CreatePixmap
	request += (char)depth;
	put16le(request, 4);
	put32(request, pixmap);
	put32(request, window);
	put16le(request, 64);
	put16le(request, 64);
	request += (char)70;				// PolyFillRectangle
	request += (char)0;
	put16le(request, 5);
	put32(request, pixmap);
	put32(request, gc);
	put16le(request, 0);
	put16le(request, 0);
	put16le(request, 64);
	put16le(request, 64);
	written = written && write(fd, request.data(), request.size())
		== (ssize_t)request.size();

	std::string error;
	// the window manager maps it (MapRequest): wait until it is viewable,
	// then draw (drawing into an unmapped window is lost)
	int mapState = -1;
	for (int i = 0; written && i < 50; i++) {
		mapState = x11_map_state(fd, window, error);
		if (mapState != 1 && mapState != 0)
			break;
		snooze(100000);
	}
	request.clear();
	request += (char)70;				// PolyFillRectangle
	request += (char)0;
	put16le(request, 5);
	put32(request, window);
	put32(request, gc);
	put16le(request, 50);
	put16le(request, 50);
	put16le(request, 40);
	put16le(request, 40);
	written = written && write(fd, request.data(), request.size())
		== (ssize_t)request.size();
	int64 inPixmap = written ? x11_pixel(fd, pixmap, 10, 10, error) : -1;
	std::string windowError;
	int64 background = written ? x11_pixel(fd, window, 5, 5, windowError) : -1;
	int64 drawn = background >= 0
		? x11_pixel(fd, window, 60, 60, windowError) : -1;
	// the window's own pixmap (Composite NameWindowPixmap): what the
	// Wayland surface shows
	uint32 named = idBase | 4;
	int64 namedBackground = -1, namedDrawn = -1;
	std::string namedError;
	if (composite != 0) {
		request.clear();
		request += (char)composite;		// CompositeNameWindowPixmap
		request += (char)6;
		put16le(request, 3);
		put32(request, window);
		put32(request, named);
		write(fd, request.data(), request.size());
		printf("CE-INFO wayland: xwayland_draw: window %s, its pixmap %s, "
			"root %s\n", x11_geometry(fd, window).c_str(),
			x11_geometry(fd, named).c_str(), x11_geometry(fd, root).c_str());
		namedBackground = x11_pixel(fd, named, 5, 5, namedError);
		if (namedBackground >= 0)
			namedDrawn = x11_pixel(fd, named, 60, 60, namedError);
	}
	close(fd);
	bool windowRead = (background == 0x123456 && drawn == 0x65a0c8)
		|| (namedBackground == 0x123456 && namedDrawn == 0x65a0c8);
	printf("CE-INFO wayland: xwayland_draw: the window's pixmap: background "
		"0x%06" B_PRIx64 ", rectangle 0x%06" B_PRIx64 "%s%s\n",
		namedBackground, namedDrawn, namedError.empty() ? "" : ": ",
		namedError.c_str());
	report("xwayland_draw", composite != 0 && windowRead
			&& inPixmap == 0x65a0c8,
		"Composite %s (the window manager's); root 0x%" B_PRIx32 " (depth %u), window 0x%" B_PRIx32
		" map state "
		"%d: background 0x%06" B_PRIx64 " (want 123456), rectangle 0x%06"
		B_PRIx64 " (want 65a0c8)%s%s; pixmap 0x%06" B_PRIx64 " (want "
		"65a0c8)%s%s", composite != 0 ? "there" : "missing", root,
		depth, window, mapState, background, drawn,
		windowError.empty() ? "" : ": ", windowError.c_str(), inPixmap,
		error.empty() ? "" : ": ", error.c_str());
}


/*!	fix/xwm-stall: Xwayland is started for a client that maps a window at
	once, 10 times. Each time the window manager must map it (MapRequest)
	within 3 s. The window manager's first round trips (xwm_create) read X
	events into xcb's queue; nothing woke it for them until the next byte
	on its connection, so the MapRequest waited until the client did
	something else (xwayland_draw failed about 1 run in 5).
*/
static void
xwayland_map_after_start_test(const std::string& socketPath,
	const std::string& cookie)
{
	int mapped = 0, slowest = 0;
	std::string failures;
	BMessenger compositor(kCompositorSignature);
	bool reset = true;
	for (int round = 0; round < 10; round++) {
		// past the compositor's limit of 3 starts a minute (harness hook)
		BMessage resetLimit('RgXr');
		BMessage resetReply;
		compositor.SendMessage(&resetLimit, &resetReply, 5000000, 5000000);
		reset = reset && resetReply.GetBool("reset", false);
		team_info info;
		int32 teamCookie = 0;
		while (get_next_team_info(&teamCookie, &info) == B_OK) {
			const char* base = strrchr(info.args, '/');
			base = base != NULL ? base + 1 : info.args;
			if (strncmp(base, "Xwayland", 8) == 0)
				kill(info.team, SIGTERM);
		}
		for (int i = 0; i < 100 && team_running("Xwayland"); i++)
			snooze(100000);
		snooze(500000);
			// (the compositor hears of the end)

		int fd = -1;
		std::string setup;
		int status = x11_setup(socketPath.c_str(), cookie, NULL, &fd, &setup);
		if (status != 1 || fd < 0) {
			failures += " setup" + std::to_string(round);
			continue;
		}
		uint32 idBase = le32(setup, 4);
		size_t vendorLength = setup.size() >= 18 ? ((unsigned char)setup[16]
			| ((unsigned char)setup[17] << 8)) : 0;
		size_t formats = setup.size() >= 22 ? (unsigned char)setup[21] : 0;
		size_t screen = 32 + ((vendorLength + 3) & ~(size_t)3) + 8 * formats;
		uint32 root = le32(setup, screen);
		uint32 window = idBase | 1;
		std::string request;
		request += (char)1;				// CreateWindow
		request += (char)0;
		put16le(request, 9);
		put32(request, window);
		put32(request, root);
		put16le(request, 20);
		put16le(request, 20);
		put16le(request, 100);
		put16le(request, 80);
		put16le(request, 0);
		put16le(request, 1);
		put32(request, 0);
		put32(request, 0x2);			// BackPixel
		put32(request, 0x204060);
		request += (char)8;				// MapWindow
		request += (char)0;
		put16le(request, 2);
		put32(request, window);
		bigtime_t start = system_time();
		bool written = write(fd, request.data(), request.size())
			== (ssize_t)request.size();
		std::string error;
		int mapState = -1;
		while (written && system_time() - start < 3000000) {
			mapState = x11_map_state(fd, window, error);
			if (mapState != 0 && mapState != 1)
				break;
			snooze(20000);
		}
		int took = (int)((system_time() - start) / 1000);
		if (mapState == 2) {
			mapped++;
			if (took > slowest)
				slowest = took;
		} else {
			failures += " round" + std::to_string(round) + "(state "
				+ std::to_string(mapState) + ")";
		}
		close(fd);
	}
	report("xwayland_map_after_start", reset && mapped == 10,
		"Xwayland started 10 times for a client that maps at once (start "
		"limit reset %s): %d mapped within 3 s (slowest %d ms)%s%s",
		reset ? "yes" : "NO", mapped, slowest,
		failures.empty() ? "" : "; not mapped:", failures.c_str());
	// later checks start Xwayland too
	BMessage resetLimit('RgXr');
	BMessage resetReply;
	compositor.SendMessage(&resetLimit, &resetReply, 5000000, 5000000);
}


//! DISPLAY as SetupEnvironment sets it, sourced in a new shell
static std::string
setup_environment_display()
{
	std::string display;
	if (FILE* shell = popen("/bin/sh -c '. /boot/system/boot/SetupEnvironment "
			">/dev/null 2>&1; echo \"$DISPLAY\"'", "r")) {
		char buffer[512] = "";
		if (fgets(buffer, sizeof(buffer), shell) != NULL)
			display = buffer;
		pclose(shell);
		while (!display.empty() && display.back() == '\n')
			display.pop_back();
	}
	return display;
}


//! An atom's number (InternAtom), or 0
static uint32
x11_atom(int fd, const char* name)
{
	std::string request;
	size_t length = strlen(name);
	request += (char)16;				// InternAtom
	request += (char)0;
	put16le(request, 2 + (length + 3) / 4);
	put16le(request, length);
	put16le(request, 0);
	request.append(name, length);
	request.append((4 - length % 4) % 4, '\0');
	unsigned char reply[32];
	std::string data, error;
	if (!x11_request(fd, request, reply, data, error))
		return 0;
	return reply[8] | (reply[9] << 8) | (reply[10] << 16)
		| ((uint32)reply[11] << 24);
}


/*!	The next event of type \a type (its 32 bytes), within \a timeout;
	other events and replies are skipped
*/
static bool
x11_wait_event(int fd, uint8 type, unsigned char* event, bigtime_t timeout)
{
	bigtime_t end = system_time() + timeout;
	while (system_time() < end) {
		struct pollfd pollFD = {fd, POLLIN, 0};
		int remaining = (int)((end - system_time()) / 1000);
		if (poll(&pollFD, 1, remaining > 0 ? remaining : 1) <= 0)
			continue;
		size_t got = 0;
		while (got < 32) {
			ssize_t bytes = read(fd, event + got, 32 - got);
			if (bytes <= 0)
				return false;
			got += bytes;
		}
		if (event[0] == 1) {
			// a reply: skip its data
			uint32 words = event[4] | (event[5] << 8) | (event[6] << 16)
				| ((uint32)event[7] << 24);
			std::string rest(words * 4, '\0');
			size_t done = 0;
			while (done < rest.size()) {
				ssize_t bytes = read(fd, &rest[done], rest.size() - done);
				if (bytes <= 0)
					return false;
				done += bytes;
			}
			continue;
		}
		if ((event[0] & 0x7f) == type)
			return true;
	}
	return false;
}


static int32
screen_coordinate(int32 value, bool vertical)
{
	BRect frame = BScreen().Frame();
	float size = vertical ? frame.Height() + 1 : frame.Width() + 1;
	return (int32)((int64)value * 32767 / (int64)size);
}


/*!	Batch 18 (R12b): a key and a click reach the X window through its
	Renga window (the harness's USB pointer and keyboard)
*/
static void
xwayland_input_test(int fd, uint32 window)
{
	unsigned char event[32];
	// a click in the middle of the window's 240x160 at (300, 200)
	printf("CE-HOST pointer usb %d %d\n", screen_coordinate(420, false),
		screen_coordinate(280, true));
	fflush(stdout);
	snooze(300000);
	printf("CE-HOST pointer_button usb down\n");
	fflush(stdout);
	snooze(100000);
	printf("CE-HOST pointer_button usb up\n");
	fflush(stdout);
	bool clicked = x11_wait_event(fd, 4, event, 5000000);	// ButtonPress
	uint32 clickWindow = clicked ? le32(std::string((char*)event, 32), 12)
		: 0;
	printf("CE-HOST sendkey a\n");
	fflush(stdout);
	bool typed = x11_wait_event(fd, 2, event, 5000000);		// KeyPress
	uint32 keyWindow = typed ? le32(std::string((char*)event, 32), 12) : 0;
	report("xwayland_input", clicked && clickWindow == window && typed
			&& keyWindow == window,
		"ButtonPress %s (window 0x%" B_PRIx32 "), KeyPress %s (window 0x%"
		B_PRIx32 "), want window 0x%" B_PRIx32, clicked ? "came" : "missing",
		clickWindow, typed ? "came" : "missing", keyWindow, window);
}


/*!	Batch 18 (R12b): the X CLIPBOARD and the Haiku clipboard, both ways.
	Haiku to X: text put on the Haiku clipboard is pasted by the X client
	(ConvertSelection to UTF8_STRING). X to Haiku: the X client takes
	CLIPBOARD and answers the window manager's requests (TARGETS, then
	UTF8_STRING); its text appears on the Haiku clipboard.
*/
static void
xwayland_clipboard_test(int fd, uint32 window)
{
	uint32 clipboardAtom = x11_atom(fd, "CLIPBOARD");
	uint32 utf8 = x11_atom(fd, "UTF8_STRING");
	uint32 targets = x11_atom(fd, "TARGETS");
	uint32 property = x11_atom(fd, "RENGA_TEST_PASTE");

	// Haiku to X
	static const char kToX[] = "Haiku to X: \xc3\xa4\xc3\xb6";
	{
		AutoLocker<BClipboard> clipboard(be_clipboard);
		if (clipboard.IsLocked() && be_clipboard->Clear() == B_OK) {
			be_clipboard->Data()->AddData("text/plain", B_MIME_TYPE, kToX,
				sizeof(kToX) - 1);
			be_clipboard->Commit();
		}
	}
	snooze(500000);
	std::string request;
	request += (char)24;				// ConvertSelection
	request += (char)0;
	put16le(request, 6);
	put32(request, window);
	put32(request, clipboardAtom);
	put32(request, utf8);
	put32(request, property);
	put32(request, 0);
	write(fd, request.data(), request.size());
	unsigned char event[32];
	std::string pasted;
	bool notified = x11_wait_event(fd, 31, event, 5000000);	// SelectionNotify
	if (notified && le32(std::string((char*)event, 32), 20) != 0) {
		request.clear();
		request += (char)20;			// GetProperty
		request += (char)1;				// delete
		put16le(request, 6);
		put32(request, window);
		put32(request, property);
		put32(request, 0);
		put32(request, 0);
		put32(request, 65536);
		unsigned char reply[32];
		std::string data, error;
		if (x11_request(fd, request, reply, data, error)) {
			uint32 length = reply[16] | (reply[17] << 8) | (reply[18] << 16)
				| ((uint32)reply[19] << 24);
			pasted = data.substr(0, std::min<size_t>(length, data.size()));
		}
	}
	report("xwayland_clipboard_to_x", pasted == kToX,
		"Haiku clipboard \"%s\" pasted in X: %s \"%s\"", kToX,
		notified ? "SelectionNotify," : "no SelectionNotify", pasted.c_str());

	// X to Haiku
	static const char kToHaiku[] = "X to Haiku: \xc3\xbc";
	request.clear();
	request += (char)22;				// SetSelectionOwner
	request += (char)0;
	put16le(request, 4);
	put32(request, window);
	put32(request, clipboardAtom);
	put32(request, 0);
	write(fd, request.data(), request.size());
	int answered = 0;
	for (int i = 0; i < 4; i++) {
		// SelectionRequest
		if (!x11_wait_event(fd, 30, event, 3000000))
			break;
		std::string e((char*)event, 32);
		uint32 requestor = le32(e, 12);
		uint32 target = le32(e, 20);
		uint32 targetProperty = le32(e, 24);
		request.clear();
		if (target == targets) {
			request += (char)18;		// ChangeProperty
			request += (char)0;
			put16le(request, 6 + 2);
			put32(request, requestor);
			put32(request, targetProperty);
			put32(request, 4);			// ATOM
			request += (char)32;
			request.append(3, '\0');
			put32(request, 2);
			put32(request, targets);
			put32(request, utf8);
		} else if (target == utf8) {
			size_t length = sizeof(kToHaiku) - 1;
			request += (char)18;		// ChangeProperty
			request += (char)0;
			put16le(request, 6 + (length + 3) / 4);
			put32(request, requestor);
			put32(request, targetProperty);
			put32(request, utf8);
			request += (char)8;
			request.append(3, '\0');
			put32(request, length);
			request.append(kToHaiku, length);
			request.append((4 - length % 4) % 4, '\0');
		} else
			targetProperty = 0;			// refused
		request += (char)25;			// SendEvent
		request += (char)0;
		put16le(request, 11);
		put32(request, requestor);
		put32(request, 0);
		std::string notify(32, '\0');
		notify[0] = 31;					// SelectionNotify
		for (int b = 0; b < 4; b++) {
			notify[4 + b] = event[4 + b];		// time
			notify[8 + b] = event[12 + b];		// requestor
			notify[12 + b] = event[16 + b];		// selection
			notify[16 + b] = event[20 + b];		// target
			notify[20 + b] = (char)((targetProperty >> (8 * b)) & 0xff);
		}
		request += notify;
		write(fd, request.data(), request.size());
		answered++;
		if (target == utf8)
			break;
	}
	std::string inHaiku;
	for (int i = 0; i < 50 && inHaiku != kToHaiku; i++) {
		snooze(100000);
		AutoLocker<BClipboard> clipboard(be_clipboard);
		const void* text;
		ssize_t size;
		if (clipboard.IsLocked() && be_clipboard->Data() != NULL
			&& be_clipboard->Data()->FindData("text/plain", B_MIME_TYPE,
				&text, &size) == B_OK) {
			inHaiku.assign((const char*)text, size);
		}
	}
	report("xwayland_clipboard_to_haiku", inHaiku == kToHaiku,
		"X CLIPBOARD \"%s\" (%d requests answered): Haiku clipboard \"%s\"",
		kToHaiku, answered, inHaiku.c_str());
}


/*!	Batch 18 (R12b): many X windows mapped and destroyed quickly, from
	several clients at once (the window manager pairs each with a Wayland
	surface and makes and removes a Renga window): the compositor stays
	the same team and a window mapped afterwards still shows.
*/
static void
xwayland_stress_test(const std::string& socketPath, const std::string& cookie)
{
	team_id before = be_roster->TeamFor(kCompositorSignature);
	static const int kClients = 4;
	static const int kRounds = 12;
	int fds[kClients];
	uint32 roots[kClients], bases[kClients];
	int connected = 0;
	for (int c = 0; c < kClients; c++) {
		std::string setup;
		fds[c] = -1;
		if (x11_setup(socketPath.c_str(), cookie, NULL, &fds[c], &setup) != 1)
			continue;
		connected++;
		bases[c] = le32(setup, 4);
		size_t vendorLength = (unsigned char)setup[16]
			| ((unsigned char)setup[17] << 8);
		size_t formats = (unsigned char)setup[21];
		roots[c] = le32(setup,
			32 + ((vendorLength + 3) & ~(size_t)3) + 8 * formats);
	}
	int sent = 0;
	for (int round = 0; round < kRounds; round++) {
		for (int c = 0; c < kClients; c++) {
			if (fds[c] < 0)
				continue;
			uint32 window = bases[c] | (uint32)(round + 1);
			std::string request;
			request += (char)1;			// CreateWindow
			request += (char)0;
			put16le(request, 9);
			put32(request, window);
			put32(request, roots[c]);
			put16le(request, 40 + 30 * c);
			put16le(request, 40 + 10 * round);
			put16le(request, 120);
			put16le(request, 80);
			put16le(request, 0);
			put16le(request, 1);
			put32(request, 0);
			put32(request, 0x2);
			put32(request, 0x406080 + round);
			request += (char)8;			// MapWindow
			request += (char)0;
			put16le(request, 2);
			put32(request, window);
			if (round > 0) {
				request += (char)4;		// DestroyWindow, the one before
				request += (char)0;
				put16le(request, 2);
				put32(request, window - 1);
			}
			if (write(fds[c], request.data(), request.size())
					== (ssize_t)request.size()) {
				sent++;
			}
		}
		snooze(30000);
	}
	snooze(1000000);
	for (int c = 0; c < kClients; c++) {
		if (fds[c] >= 0)
			close(fds[c]);
	}
	snooze(1000000);
	team_id after = be_roster->TeamFor(kCompositorSignature);
	report("xwayland_stress", connected == kClients && after == before
			&& after >= 0,
		"%d clients, %d windows mapped and destroyed; compositor team %"
		B_PRId32 " before, %" B_PRId32 " after", connected, sent, before,
		after);
}


// #pragma mark - review of #134


//! A connection's setup facts: its resource id base and the root window
struct XConnection {
	int fd = -1;
	uint32 base = 0;
	uint32 root = 0;
	uint32 next = 1;

	bool Open(const std::string& socketPath, const std::string& cookie)
	{
		std::string setup;
		if (x11_setup(socketPath.c_str(), cookie, NULL, &fd, &setup) != 1)
			return false;
		base = le32(setup, 4);
		size_t vendorLength = (unsigned char)setup[16]
			| ((unsigned char)setup[17] << 8);
		size_t formats = (unsigned char)setup[21];
		root = le32(setup,
			32 + ((vendorLength + 3) & ~(size_t)3) + 8 * formats);
		return true;
	}

	~XConnection()
	{
		if (fd >= 0)
			close(fd);
	}

	//! A window (InputOutput, CopyFromParent); \a overrideRedirect, a
	//! background colour; mapped if \a map
	uint32 Window(int x, int y, int width, int height, uint32 color,
		bool overrideRedirect, bool map)
	{
		uint32 window = base | next++;
		std::string request;
		request += (char)1;
		request += (char)0;
		put16le(request, overrideRedirect ? 10 : 9);
		put32(request, window);
		put32(request, root);
		put16le(request, x);
		put16le(request, y);
		put16le(request, width);
		put16le(request, height);
		put16le(request, 0);
		put16le(request, 1);
		put32(request, 0);
		put32(request, 0x2 | (overrideRedirect ? 0x200 : 0));
		put32(request, color);
		if (overrideRedirect)
			put32(request, 1);
		if (map) {
			request += (char)8;
			request += (char)0;
			put16le(request, 2);
			put32(request, window);
		}
		write(fd, request.data(), request.size());
		return window;
	}

	//! ConvertSelection of \a selection to \a target into \a property
	void Convert(uint32 requestor, uint32 selection, uint32 target,
		uint32 property)
	{
		std::string request;
		request += (char)24;
		request += (char)0;
		put16le(request, 6);
		put32(request, requestor);
		put32(request, selection);
		put32(request, target);
		put32(request, property);
		put32(request, 0);
		write(fd, request.data(), request.size());
	}
};


static void
haiku_clipboard_set(const std::string& text)
{
	AutoLocker<BClipboard> clipboard(be_clipboard);
	if (clipboard.IsLocked() && be_clipboard->Clear() == B_OK) {
		be_clipboard->Data()->AddData("text/plain", B_MIME_TYPE, text.data(),
			text.size());
		be_clipboard->Commit();
	}
}


static std::string
haiku_clipboard_text()
{
	AutoLocker<BClipboard> clipboard(be_clipboard);
	const void* text;
	ssize_t size;
	if (clipboard.IsLocked() && be_clipboard->Data() != NULL
		&& be_clipboard->Data()->FindData("text/plain", B_MIME_TYPE, &text,
			&size) == B_OK) {
		return std::string((const char*)text, size);
	}
	return "";
}


/*!	Review of #134 (1): only the client of the focused X window may read
	the Haiku clipboard or put its CLIPBOARD on it. The focused window is
	\a focusedWindow (on connection \a focusedFD); a second client without
	a focused window tries both.
*/
static void
xwayland_clipboard_focus_test(const std::string& socketPath,
	const std::string& cookie, int focusedFD, uint32 focusedWindow)
{
	XConnection background;
	if (!background.Open(socketPath, cookie)) {
		report("xwayland_clipboard_background", false, "no connection");
		return;
	}
	uint32 clipboardAtom = x11_atom(background.fd, "CLIPBOARD");
	uint32 utf8 = x11_atom(background.fd, "UTF8_STRING");
	uint32 property = x11_atom(background.fd, "RENGA_TEST_STEAL");
	uint32 requestor = background.Window(0, 0, 10, 10, 0, false, false);

	// read: a native copy, then the background client asks for it
	static const char kSecret[] = "native secret";
	haiku_clipboard_set(kSecret);
	snooze(500000);
	background.Convert(requestor, clipboardAtom, utf8, property);
	unsigned char event[32];
	bool notified = x11_wait_event(background.fd, 31, event, 5000000);
	uint32 answer = notified ? le32(std::string((char*)event, 32), 20) : 1;

	// replace: the background client takes CLIPBOARD
	std::string request;
	request += (char)22;				// SetSelectionOwner
	request += (char)0;
	put16le(request, 4);
	put32(request, requestor);
	put32(request, clipboardAtom);
	put32(request, 0);
	write(background.fd, request.data(), request.size());
	bool asked = x11_wait_event(background.fd, 30, event, 3000000);
	snooze(500000);
	std::string after = haiku_clipboard_text();

	// the focused client still may read it
	XConnection focused;
	focused.fd = focusedFD;
	uint32 focusedProperty = x11_atom(focusedFD, "RENGA_TEST_PASTE2");
	haiku_clipboard_set(kSecret);
	snooze(500000);
	focused.Convert(focusedWindow, clipboardAtom, utf8, focusedProperty);
	bool focusedNotified = x11_wait_event(focusedFD, 31, event, 5000000);
	uint32 focusedAnswer = focusedNotified
		? le32(std::string((char*)event, 32), 20) : 0;
	focused.fd = -1;

	report("xwayland_clipboard_background", notified && answer == 0
			&& !asked && after == kSecret && focusedNotified
			&& focusedAnswer != 0,
		"background client: paste %s; its CLIPBOARD %s, Haiku clipboard "
		"\"%s\" (want \"%s\"); the focused client's paste %s",
		!notified ? "unanswered" : answer == 0 ? "refused" : "ANSWERED",
		asked ? "was ASKED FOR (taken)" : "was ignored", after.c_str(),
		kSecret, focusedNotified && focusedAnswer != 0 ? "answered"
			: "refused");
}


/*!	Review of #134 (2): pastes that never finish (INCR, the property never
	deleted) are limited per client and time out: of 8 requests from one
	client at most 4 are taken; 11 s later a new one is taken again.
*/
static void
xwayland_paste_limits_test(const std::string& socketPath,
	const std::string& cookie, int focusedFD, uint32 focusedWindow)
{
	std::string big(256 * 1024, 'x');
	haiku_clipboard_set(big);
	snooze(500000);
	uint32 clipboardAtom = x11_atom(focusedFD, "CLIPBOARD");
	uint32 utf8 = x11_atom(focusedFD, "UTF8_STRING");
	uint32 property = x11_atom(focusedFD, "RENGA_TEST_INCR");
	XConnection focused;
	focused.fd = focusedFD;
	focused.base = focusedWindow & 0xffe00000;
	focused.root = 0;
	// requestor windows of the focused client: children of its window
	std::vector<uint32> requestors;
	for (int i = 0; i < 8; i++) {
		uint32 window = focusedWindow + 100 + i;
		std::string request;
		request += (char)1;
		request += (char)0;
		put16le(request, 8);
		put32(request, window);
		put32(request, focusedWindow);
		put16le(request, 0);
		put16le(request, 0);
		put16le(request, 1);
		put16le(request, 1);
		put16le(request, 0);
		put16le(request, 1);
		put32(request, 0);
		put32(request, 0);
		write(focusedFD, request.data(), request.size());
		requestors.push_back(window);
	}
	for (uint32 requestor : requestors)
		focused.Convert(requestor, clipboardAtom, utf8, property);
	int taken = 0, refused = 0;
	unsigned char event[32];
	while (x11_wait_event(focusedFD, 31, event, 2000000)) {
		if (le32(std::string((char*)event, 32), 20) != 0)
			taken++;
		else
			refused++;
	}
	team_id team = be_roster->TeamFor(kCompositorSignature);
	snooze(11000000);
	focused.Convert(requestors[0], clipboardAtom, utf8, property);
	bool laterTaken = x11_wait_event(focusedFD, 31, event, 5000000)
		&& le32(std::string((char*)event, 32), 20) != 0;
	focused.fd = -1;
	report("xwayland_paste_limits", taken >= 1 && taken <= 4 && refused >= 4
			&& laterTaken && be_roster->TeamFor(kCompositorSignature) == team,
		"8 unfinished INCR pastes from one client: %d taken, %d refused "
		"(want 1-4, >= 4); after 11 s a new one %s; compositor team %s",
		taken, refused, laterTaken ? "taken" : "NOT taken",
		be_roster->TeamFor(kCompositorSignature) == team ? "unchanged"
			: "CHANGED");
	haiku_clipboard_set("");
}


class ColorWindow: public BWindow {
public:
	ColorWindow(BRect frame, rgb_color color)
		:
		BWindow(frame, "Renga native test", B_TITLED_WINDOW_LOOK,
			B_NORMAL_WINDOW_FEEL, B_ASYNCHRONOUS_CONTROLS)
	{
		BView* view = new BView(Bounds(), "color", B_FOLLOW_ALL, 0);
		view->SetViewColor(color);
		AddChild(view);
	}
};


/*!	Review of #134 (3, 4): an X popup (override-redirect) cannot cover a
	native window while that is active; one placed off the screen is
	clamped onto it; absurd size hints do not reach the window.
*/
static void
xwayland_popup_test(const std::string& socketPath, const std::string& cookie)
{
	XConnection x;
	if (!x.Open(socketPath, cookie)) {
		report("xwayland_popup_confined", false, "no connection");
		return;
	}
	BRect native(200, 300, 459, 459);
	ColorWindow* window = new ColorWindow(native,
		make_color(0xd0, 0x20, 0x30));
	window->Show();
	snooze(500000);
	window->Activate(true);
	snooze(500000);
	uint32 popup = x.Window(200, 300, 260, 160, 0x10e020, true, true);
	snooze(1500000);
	int32 green = count_pixels(0x20, 0xe0, 0x10);
	// off the screen
	uint32 far = x.Window(30000, 30000, 100, 100, 0x10e021, true, true);
	snooze(1500000);
	std::string geometry = x11_geometry(x.fd, far);
	int fx = 0, fy = 0, fw = 0, fh = 0;
	sscanf(geometry.c_str(), "%dx%d%d%d", &fw, &fh, &fx, &fy);
	BRect screen = BScreen().Frame();
	bool clamped = fx >= 0 && fy >= 0 && fx + fw <= screen.Width() + 1
		&& fy + fh <= screen.Height() + 1;
	report("xwayland_popup_confined", green == 0 && clamped,
		"an X popup over the active native window: %" B_PRId32 " of its "
		"pixels on screen (want 0); one at (30000, 30000): %s (%s)",
		green, geometry.c_str(), clamped ? "on the screen" : "OFF the screen");
	if (window->Lock())
		window->Quit();
	(void)popup;

	// WM_NORMAL_HINTS asking for a 2^30 minimum size
	uint32 huge = x.Window(100, 100, 120, 80, 0x335577, false, false);
	std::string request;
	request += (char)18;				// ChangeProperty
	request += (char)0;
	put16le(request, 6 + 18);
	put32(request, huge);
	put32(request, 40);					// WM_NORMAL_HINTS
	put32(request, 41);					// WM_SIZE_HINTS
	request += (char)32;
	request.append(3, '\0');
	put32(request, 18);
	put32(request, 0x10 | 0x20);		// PMinSize, PMaxSize
	for (int i = 0; i < 4; i++)
		put32(request, 0);
	put32(request, 1 << 30);			// min
	put32(request, 1 << 30);
	put32(request, 1 << 30);			// max
	put32(request, 1 << 30);
	for (int i = 0; i < 9; i++)
		put32(request, 0);
	request += (char)18;				// ChangeProperty WM_NAME
	request += (char)0;
	put16le(request, 6 + 3);
	put32(request, huge);
	put32(request, 39);
	put32(request, 31);
	request += (char)8;
	request.append(3, '\0');
	put32(request, 10);
	request.append("Renga huge", 10);
	request.append(2, '\0');
	request += (char)8;					// MapWindow
	request += (char)0;
	put16le(request, 2);
	put32(request, huge);
	write(x.fd, request.data(), request.size());
	bool shown = false;
	BRect frame;
	for (int i = 0; i < 50 && !shown; i++) {
		snooze(100000);
		team_id team = be_roster->TeamFor(kCompositorSignature);
		int32 count = 0;
		int32* tokens = get_token_list(team, &count);
		for (int32 t = 0; tokens != NULL && t < count && !shown; t++) {
			client_window_info* info = get_window_info(tokens[t]);
			if (info == NULL)
				continue;
			if (strstr(info->name, "Renga huge") != NULL) {
				shown = true;
				frame = BRect(info->window_left, info->window_top,
					info->window_right, info->window_bottom);
			}
			free(info);
		}
		free(tokens);
	}
	report("xwayland_huge_hints", shown && frame.Width() < 32768
			&& frame.Height() < 32768,
		"a window asking for a 2^30 minimum: %s, frame %.0fx%.0f",
		shown ? "shown" : "NOT shown", frame.Width() + 1,
		frame.Height() + 1);
}


/*!	Batch 18 (R12b): an X11 program's window on screen, through the
	compositor's X window manager: a titled 240x160 window of colour
	0x2a7bc4 is mapped; a Renga window with its title shows it.
*/
static void
xwayland_window_test(const std::string& socketPath, const std::string& cookie)
{
	static const char kTitle[] = "Renga X11 test";
	int fd = -1;
	std::string setup;
	int status = x11_setup(socketPath.c_str(), cookie, NULL, &fd, &setup);
	if (status != 1 || fd < 0) {
		report("xwayland_window", false, "setup with the cookie: status %d",
			status);
		return;
	}
	uint32 idBase = le32(setup, 4);
	size_t vendorLength = setup.size() >= 18
		? ((unsigned char)setup[16] | ((unsigned char)setup[17] << 8)) : 0;
	size_t formats = setup.size() >= 22 ? (unsigned char)setup[21] : 0;
	size_t screen = 32 + ((vendorLength + 3) & ~(size_t)3) + 8 * formats;
	uint32 root = le32(setup, screen);
	uint32 window = idBase | 1;

	std::string request;
	request += (char)1;					// CreateWindow
	request += (char)0;
	put16le(request, 10);
	put32(request, window);
	put32(request, root);
	put16le(request, 300);
	put16le(request, 200);
	put16le(request, 240);
	put16le(request, 160);
	put16le(request, 0);
	put16le(request, 1);				// InputOutput
	put32(request, 0);
	put32(request, 0x2 | 0x800);		// BackPixel, EventMask
	put32(request, 0x2a7bc4);
	put32(request, 0x1 | 0x4);			// KeyPress, ButtonPress
	size_t titleLength = sizeof(kTitle) - 1;
	request += (char)18;				// ChangeProperty
	request += (char)0;					// Replace
	put16le(request, 6 + (titleLength + 3) / 4);
	put32(request, window);
	put32(request, 39);					// WM_NAME
	put32(request, 31);					// STRING
	request += (char)8;					// format
	request.append(3, '\0');
	put32(request, titleLength);
	request.append(kTitle, titleLength);
	request.append((4 - titleLength % 4) % 4, '\0');
	request += (char)8;					// MapWindow
	request += (char)0;
	put16le(request, 2);
	put32(request, window);
	bool written = write(fd, request.data(), request.size())
		== (ssize_t)request.size();

	bool titled = false;
	int32 pixels = 0;
	for (int i = 0; written && i < 100 && (!titled || pixels < 240 * 160 / 2);
			i++) {
		snooze(100000);
		titled = compositor_window_with(kTitle);
		pixels = count_pixels(0xc4, 0x7b, 0x2a);
	}
	if (titled) {
		printf("CE-HOST screenshot xwayland_window\n");
		fflush(stdout);
		snooze(1000000);
	}
	report("xwayland_window", titled && pixels >= 240 * 160 / 2,
		"a Renga window titled \"%s\": %s; the X window's colour on screen: "
		"%" B_PRId32 " pixels (want >= %d)", kTitle, titled ? "yes" : "no",
		pixels, 240 * 160 / 2);
	if (titled) {
		xwayland_input_test(fd, window);
		xwayland_clipboard_test(fd, window);
		xwayland_clipboard_focus_test(socketPath, cookie, fd, window);
		xwayland_paste_limits_test(socketPath, cookie, fd, window);
		xwayland_popup_test(socketPath, cookie);
	}
	close(fd);
}


/*!	Batch 18 (R12): X11 programs through Xwayland, started by the
	compositor on demand. Its socket is <runtime>/X0 (the user's 0600
	socket), nothing runs before a client comes, a client with the cookie
	from <runtime>/Xauthority (the user's 0600 file) gets the server
	(vendor "Renga"), one without it is refused, and another uid cannot
	connect. Off by default until R12b; the test switches it on and off
	again. Without the xwayland package (RengaPorts) nothing is checked.
*/
static void
xwayland_test()
{
	if (access("/boot/system/bin/Xwayland", X_OK) != 0) {
		printf("CE-INFO wayland: no Xwayland in this image (RengaPorts' "
			"xwayland package): the xwayland checks are skipped\n");
		return;
	}
	std::string runtime = getenv("XDG_RUNTIME_DIR") != NULL
		? getenv("XDG_RUNTIME_DIR") : runtime_dir_default();
	std::string socketPath = runtime + "/X0";
	std::string authPath = runtime + "/Xauthority";
	std::string waylandPath = runtime + "/wayland-0";

	// On by default since R12b (the X window manager): with no choice in
	// the settings, the compositor listens on X0 and SetupEnvironment sets
	// DISPLAY.
	std::string defaultSettings = std::string(getenv("HOME") != NULL
		? getenv("HOME") : "/boot/home") + "/config/settings/Renga/wayland";
	bool noChoice = true;
	if (FILE* file = fopen(defaultSettings.c_str(), "r")) {
		char line[256];
		while (fgets(line, sizeof(line), file) != NULL) {
			if (strstr(line, "xwayland") != NULL)
				noChoice = false;
		}
		fclose(file);
	}
	bool socketThere = access(socketPath.c_str(), F_OK) == 0;
	std::string defaultDisplay = setup_environment_display();
	report("xwayland_default_on", noChoice && socketThere
			&& defaultDisplay == socketPath,
		"no xwayland line: %s; X0 %s; SetupEnvironment's DISPLAY \"%s\"",
		noChoice ? "yes" : "no", socketThere ? "there" : "absent",
		defaultDisplay.c_str());

	// review of #132 (1): switching only the compositor records no X11
	// choice, so a later default (R12b: on) still applies
	std::string settings = std::string(getenv("HOME") != NULL
		? getenv("HOME") : "/boot/home") + "/config/settings/Renga/wayland";
	unlink(settings.c_str());
	int compositorSwitch = system((std::string(kScreen) + " --wayland on")
		.c_str());
	std::string text;
	if (FILE* file = fopen(settings.c_str(), "r")) {
		char buffer[512];
		size_t bytes = fread(buffer, 1, sizeof(buffer) - 1, file);
		buffer[bytes] = '\0';
		text = buffer;
		fclose(file);
	}
	report("xwayland_setting_untouched", compositorSwitch == 0
			&& text.find("xwayland") == std::string::npos,
		"\"Screen --wayland on\" (exit %d) wrote: %s", compositorSwitch,
		text.find("xwayland") == std::string::npos ? "no xwayland line"
			: "an xwayland line");

	// review of #132 (6): a bare "xwayland" line means on, for
	// SetupEnvironment as for the settings parser
	if (FILE* file = fopen(settings.c_str(), "w")) {
		fputs("xwayland\n", file);
		fclose(file);
	}
	std::string environmentDisplay = setup_environment_display();
	unlink(settings.c_str());
	// review of #134 (7): a trailing comment, as driver_settings reads it
	if (FILE* file = fopen(settings.c_str(), "w")) {
		fputs("xwayland false # off for now\n", file);
		fclose(file);
	}
	std::string commentedDisplay = setup_environment_display();
	unlink(settings.c_str());
	report("xwayland_comment_line", commentedDisplay.empty(),
		"\"xwayland false # off for now\": SetupEnvironment's DISPLAY \"%s\" "
		"(want none)", commentedDisplay.c_str());
	report("xwayland_bare_line", environmentDisplay == socketPath,
		"a bare \"xwayland\" line: SetupEnvironment sets DISPLAY \"%s\" "
		"(want %s)", environmentDisplay.c_str(), socketPath.c_str());

	// on: the setting, then the compositor restarted (it reads it at start)
	int switched = system((std::string(kScreen) + " --xwayland on").c_str());
	system((std::string(kScreen) + " --wayland off").c_str());
	wait_for(compositor_stopped, NULL, 10);
	system((std::string(kScreen) + " --wayland on").c_str());
	bool listening = wait_for(compositor_listening, socketPath.c_str(), 15)
		&& wait_for(compositor_listening, waylandPath.c_str(), 5);
	report("xwayland_switch_on", switched == 0 && listening,
		"Screen --xwayland on: exit %d; after the compositor's restart X0 %s",
		switched, listening ? "listens" : "is missing");
	if (!listening)
		return;

	struct stat st;
	bool socketOK = lstat(socketPath.c_str(), &st) == 0
		&& S_ISSOCK(st.st_mode) && st.st_uid == getuid()
		&& (st.st_mode & 0777) == 0600;
	bool before = team_running("Xwayland");
	std::string cookie = read_cookie(authPath.c_str());
	std::string vendor;
	int status = x11_setup(socketPath.c_str(), cookie, &vendor);
	bool after = team_running("Xwayland");
	report("xwayland_on_demand", socketOK && !before && status == 1
			&& vendor.find("Renga") != std::string::npos && after,
		"%s %s; Xwayland before %d, after %d; setup with the cookie (%zu "
		"bytes): status %d, vendor \"%s\"", socketPath.c_str(),
		socketOK ? "the user's 0600 socket" : "not the user's 0600 socket",
		before, after, cookie.size(), status, vendor.c_str());

	xwayland_draw_test(socketPath, cookie);
	xwayland_stress_test(socketPath, cookie);
	xwayland_window_test(socketPath, cookie);
	xwayland_map_after_start_test(socketPath, cookie);

	// review of #132 (4): one cookie per compositor start, so a client
	// that read it just before Xwayland's idle exit still gets in: after
	// Xwayland ends, the file is unchanged and the next start takes it
	team_info info;
	int32 teamCookie = 0;
	while (get_next_team_info(&teamCookie, &info) == B_OK) {
		const char* base = strrchr(info.args, '/');
		base = base != NULL ? base + 1 : info.args;
		if (strncmp(base, "Xwayland", 8) == 0)
			kill(info.team, SIGTERM);
	}
	for (int i = 0; i < 100 && team_running("Xwayland"); i++)
		snooze(100000);
	snooze(500000);
		// (the compositor hears of the end)
	std::string laterCookie = read_cookie(authPath.c_str());
	int keptStatus = x11_setup(socketPath.c_str(), cookie, &vendor);
	report("xwayland_cookie_kept", laterCookie == cookie && keptStatus == 1,
		"after Xwayland ended: cookie file %s; the next start with the "
		"cookie read before: status %d (want 1)",
		laterCookie == cookie ? "unchanged" : "changed", keptStatus);

	int refused = x11_setup(socketPath.c_str(), "", NULL);
	report("xwayland_no_cookie", refused == 0,
		"setup without the cookie: status %d (want 0, refused)", refused);

	// another uid
	int pipeFDs[2];
	int answer = -1;
	if (pipe(pipeFDs) == 0) {
		pid_t child = fork();
		if (child == 0) {
			close(pipeFDs[0]);
			// the connect error, or 0 when it connected
			int result = -1;
			if (setgid(1001) == 0 && setuid(1001) == 0) {
				result = x11_setup(socketPath.c_str(), cookie, NULL) == -1
					? sConnectError : 0;
			}
			write(pipeFDs[1], &result, sizeof(result));
			_exit(0);
		}
		close(pipeFDs[1]);
		if (child > 0) {
			read(pipeFDs[0], &answer, sizeof(answer));
			waitpid(child, NULL, 0);
		}
		close(pipeFDs[0]);
	}
	bool noTmpSocket = access("/tmp/.X11-unix/X0", F_OK) != 0;
	report("xwayland_no_tmp_socket", noTmpSocket, "/tmp/.X11-unix/X0 %s",
		noTmpSocket ? "absent: the socket is only in the runtime directory"
			: "exists");
	report("xwayland_other_uid", answer == EACCES,
		"uid 1001 connecting to X0, with the cookie: %s",
		answer == -1 ? "not tried" : answer == 0 ? "connected"
			: strerror(answer));

	bool authOK = lstat(authPath.c_str(), &st) == 0 && S_ISREG(st.st_mode)
		&& st.st_uid == getuid() && (st.st_mode & 0777) == 0600
		&& cookie.size() == 16;
	report("xwayland_auth_file", authOK, "%s: %s, cookie %zu bytes",
		authPath.c_str(), authOK ? "the user's 0600 file" : "not the user's "
			"0600 file", cookie.size());

	// off again (the image's default): no X socket after a restart
	switched = system((std::string(kScreen) + " --xwayland off").c_str());
	system((std::string(kScreen) + " --wayland off").c_str());
	wait_for(compositor_stopped, NULL, 10);
	system((std::string(kScreen) + " --wayland on").c_str());
	listening = wait_for(compositor_listening, waylandPath.c_str(), 15);
	snooze(500000);
	bool gone = access(socketPath.c_str(), F_OK) != 0;
	report("xwayland_switch_off", switched == 0 && listening && gone,
		"Screen --xwayland off: exit %d; after the compositor's restart: "
		"Wayland %s, X0 %s", switched, listening ? "listens" : "missing",
		gone ? "gone" : "still there");

	// the image's default again (on): no choice in the settings
	unlink(settings.c_str());
	system((std::string(kScreen) + " --wayland off").c_str());
	wait_for(compositor_stopped, NULL, 10);
	system((std::string(kScreen) + " --wayland on").c_str());
	wait_for(compositor_listening, socketPath.c_str(), 15);
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);

	// BScreen and the clipboard need a BApplication.
	BApplication application("application/x-vnd.Renga-WaylandTest");

	package_test();

	if (getenv("XDG_RUNTIME_DIR") == NULL)
		setenv("XDG_RUNTIME_DIR", runtime_dir_default().c_str(), 1);
	std::string socketPath = std::string(getenv("XDG_RUNTIME_DIR"))
		+ "/wayland-0";

	bool running = be_roster->IsRunning(kCompositorSignature);
	bool started = false;
	if (!running) {
		started = be_roster->Launch(kCompositorSignature) == B_OK;
		entry_ref ref;
		if (!started && get_ref_for_path(
				"/boot/system/servers/wayland_compositor", &ref) == B_OK) {
			started = be_roster->Launch(&ref) == B_OK;
		}
		for (int i = 0; i < 100 && access(socketPath.c_str(), F_OK) != 0; i++)
			snooze(100000);
		running = be_roster->IsRunning(kCompositorSignature);
	}
	report("compositor", running, "%s%s", kCompositorSignature,
		started ? " (started by the test: launch job off or not ready)"
			: " (started by launch_daemon)");

	struct stat st;
	bool isSocket = stat(socketPath.c_str(), &st) == 0 && S_ISSOCK(st.st_mode);
	report("socket", isSocket, "%s %s", socketPath.c_str(),
		isSocket ? "is a socket" : strerror(errno));
	runtime_private_test();
	runtime_checks_test();
	xwayland_test();

	Client client;
	client.display = wl_display_connect(NULL);
	if (client.display == NULL) {
		report("connect", false, "wl_display_connect: %s", strerror(errno));
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return 1;
	}
	client.registry = wl_display_get_registry(client.display);
	wl_registry_add_listener(client.registry, &kRegistryListener, &client);
	int roundtrip = wl_display_roundtrip(client.display);
	report("connect", roundtrip >= 0, "roundtrip %d", roundtrip);

	wl_display_roundtrip(client.display);
		// the bound globals' initial events
	std::string list;
	for (const std::string& global : client.globals)
		list += global + " ";
	const char* wanted[] = { "wl_compositor", "wl_subcompositor", "wl_shm",
		"wl_seat", "wl_data_device_manager", "xdg_wm_base", "wp_viewporter",
		"wl_output", NULL };
	std::string missing;
	for (int i = 0; wanted[i] != NULL; i++) {
		if (!has_global(client, wanted[i]))
			missing += std::string(wanted[i]) + " ";
	}
	report("globals", missing.empty(), "offered: %s%s%s", list.c_str(),
		missing.empty() ? "" : "; missing: ", missing.c_str());

	int32 screens = 0;
	BRect frame;
	{
		BScreen screen;
		frame = screen.Frame();
		screens = 1;
		while (screen.SetToNext() == B_OK)
			screens++;
	}
	bool outputsMatch = (int32)client.outputs.size() == screens;
	std::string modes;
	for (OutputInfo* info : client.outputs) {
		char mode[48];
		snprintf(mode, sizeof(mode), "%dx%d%s ", (int)info->width,
			(int)info->height, info->done ? "" : " (no done)");
		modes += mode;
		if (!info->done)
			outputsMatch = false;
	}
	if (!client.outputs.empty()
		&& (client.outputs[0]->width != frame.IntegerWidth() + 1
			|| client.outputs[0]->height != frame.IntegerHeight() + 1)) {
		outputsMatch = false;
	}
	report("outputs", outputsMatch, "%d wl_output for %d screen(s): %s"
		"(first screen %dx%d)", (int)client.outputs.size(), (int)screens,
		modes.c_str(), (int)frame.IntegerWidth() + 1,
		(int)frame.IntegerHeight() + 1);

	report("shm_formats", client.argb && client.xrgb, "ARGB8888 %s, "
		"XRGB8888 %s", client.argb ? "yes" : "no",
		client.xrgb ? "yes" : "no");

	window_test(client);
	clients_test(client);
	toplevel_gone_test(client);
	shm_pool_limits_test();
	frame_latency_info(client);
	killed_mid_frame_test();
	clipboard_test(client);
	linux_client_test();
	linux_sdl_window_test();

	// The same compositor team keeps running once the client and its
	// window, surfaces and buffers are gone (launch_daemon would restart a
	// crashed one under a new team ID).
	team_id before = be_roster->TeamFor(kCompositorSignature);
	wl_display_disconnect(client.display);
	snooze(1500000);
	team_id after = be_roster->TeamFor(kCompositorSignature);
	report("disconnect", before >= 0 && after == before,
		"compositor team %d before, %d after the client went away",
		(int)before, (int)after);

	switch_test(socketPath);
	// last: Chromium's start-up is long, and the compositor's switch test
	// above must not see its connection
	chrome_window_test();

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	fflush(stdout);
	return sFailures != 0;
}
