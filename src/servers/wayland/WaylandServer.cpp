#include <unistd.h>
#include "WaylandServer.h"
#include "Wayland.h"
#include "HaikuShm.h"
#include "HaikuCompositor.h"
#include "HaikuSubcompositor.h"
#include "HaikuViewporter.h"
#include "HaikuXdgShell.h"
#include "HaikuXdgSurface.h"
#include "HaikuXdgToplevel.h"
#include "HaikuOutput.h"
#include "HaikuDataDeviceManager.h"
#include "HaikuSeat.h"
#include "HaikuTextInput.h"
#include "HaikuXdgDecoration.h"
#include "HaikuServerDecoration.h"
#include "RengaProtocols.h"
#include "RengaClients.h"
#include "HaikuGpuSync.h"
#include "WaylandEnv.h"
#include "XWayland.h"

extern "C" void RengaXwmShowPendingPopups();
extern "C" void renga_xwm_dispatch_queued(void);

#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include <xdg-shell-protocol.h>
#include <stdio.h>
#include <new>
#include <vector>

#include <Application.h>
#include <String.h>
#include <File.h>
#include <OS.h>
#include <RuntimeDirectory.h>
#include <AppFileInfo.h>
#include <kernel/image.h>

#include "AppKitPtrs.h"
#include <wayland_clients.h>


static void Assert(bool cond) {if (!cond) abort();}


static struct wl_display *sDisplay;

ServerHandler gServerHandler;
BMessenger gServerMessenger;
BLooper *gWaylandLooper;


ServerHandler::ServerHandler(): BHandler("server")
{}

void ServerHandler::MessageReceived(BMessage *msg)
{
	switch (msg->what) {
	case dispatchMsg:
		DispatchEvents();
		return;
	case checkScreensMsg:
		// Renga: wl_output hot-plug (HaikuOutput.cpp)
		if (sDisplay != NULL)
			HaikuOutputCheckScreens(sDisplay);
		return;
	case pushClientsMsg:
		// Renga (batch 12): the Deskbar's per-program entries
		RengaClientsPush();
		return;
	case xwmShowPopupsMsg:
		// Renga (R12b, review of #134): RengaXwmWindow.cpp
		RengaXwmShowPendingPopups();
		return;
	case xwaylandExitedMsg:
		// Renga (R12): watch the X socket again (XWayland.cpp)
		XWaylandExited(msg->GetInt32("status", 0));
		return;
	case flushMsg:
		// Renga: a window thread queued events (WaylandRequestFlush());
		// WaylandLooper::DispatchMessage() flushes after this
		return;
	default:
		break;
	}
	BHandler::MessageReceived(msg);
}


class Application: public BApplication {
public:
	Application(const char *signature);
	virtual ~Application() = default;

	void MessageReceived(BMessage *msg) override;
	bool QuitRequested() override;
};

Application::Application(const char *signature): BApplication(signature)
{
}

void Application::MessageReceived(BMessage *msg)
{
	switch (msg->what) {
	case B_KEY_MAP_LOADED: {
		// Renga: every client gets the new keymap.
		if (sDisplay == NULL) return;
		WaylandEnv env(this);
		struct wl_list *clients = wl_display_get_client_list(sDisplay);
		struct wl_client *client;
		wl_client_for_each(client, clients) {
			HaikuSeatGlobal *seat = HaikuGetSeat(client);
			if (seat != NULL)
				seat->UpdateKeymap();
		}
		return;
	}
	case kMsgDisplayScaleChanged: {
		// Renga (batch 12): Renguin Manager changed the display scale
		if (sDisplay == NULL) return;
		{
			WaylandEnv env(this);
			HaikuDisplayScaleChanged(sDisplay);
		}
		BMessage reply(B_REPLY);
		reply.AddBool("applied", true);
		msg->SendReply(&reply);
		return;
	}
	case kMsgListWaylandClients: {
		// Renga (batch 12): the Deskbar (or the harness) asks which
		// program each window belongs to; "push": also send the list to
		// the Deskbar (the Renguin Manager's switch changed)
		BMessage reply;
		{
			WaylandEnv env(this);
			RengaClientsList(&reply);
			if (msg->GetBool("push", false))
				RengaClientsChanged();
		}
		msg->SendReply(&reply);
		return;
	}
	case 'RgTz': {
		// Renga harness (wayland_test toplevel_gone_resize, batch 14):
		// the next destroyed xdg_toplevel's window gets a resize first
		extern bool gRengaTestResizeAfterDestroy;
		if (access("/boot/system/non-packaged/data/ce-harness", F_OK) == 0)
			gRengaTestResizeAfterDestroy = true;
		BMessage reply(B_REPLY);
		reply.AddBool("armed", gRengaTestResizeAfterDestroy);
		msg->SendReply(&reply);
		return;
	}
	case 'RgXr': {
		// Renga harness (wayland_test xwayland_map_after_start,
		// fix/xwm-stall): forget Xwayland's counted starts (3 a minute)
		bool reset = access("/boot/system/non-packaged/data/ce-harness",
			F_OK) == 0;
		if (reset)
			XWaylandResetStartLimit();
		BMessage reply(B_REPLY);
		reply.AddBool("reset", reset);
		msg->SendReply(&reply);
		return;
	}
	case 'RgTa':
	case 'RgTr':
	case 'RgTq': {
		// Renga harness (wayland_protocols_test fixes_v2.*): a spare
		// wl_fixes global to add, retire (wl_fixes v2 removal) and ask
		// about; it does nothing a client could not get from the real one.
		static std::vector<HaikuFixesGlobal*> sTestGlobals;
		BMessage reply(B_REPLY);
		if (sDisplay == NULL) return;
		WaylandEnv env(this);
		if (msg->what == 'RgTa') {
			HaikuFixesGlobal *global = HaikuFixesGlobal::Create(sDisplay);
			if (global != NULL) {
				sTestGlobals.push_back(global);
				reply.AddUInt32("name",
					wl_global_get_name(global->ToGlocal(), NULL));
			}
		} else if (msg->what == 'RgTr') {
			uint32 name = msg->GetUInt32("name", 0);
			for (size_t i = 0; i < sTestGlobals.size(); i++) {
				if (wl_global_get_name(sTestGlobals[i]->ToGlocal(), NULL)
						!= name)
					continue;
				HaikuFixesGlobal *global = sTestGlobals[i];
				sTestGlobals.erase(sTestGlobals.begin() + i);
				global->Retire();
				reply.AddBool("retired", true);
				break;
			}
		} else {
			reply.AddBool("pending",
				RengaRetiredGlobalPending(msg->GetUInt32("name", 0)));
		}
		msg->SendReply(&reply);
		return;
	}
	}
	return BApplication::MessageReceived(msg);
}

bool Application::QuitRequested()
{
	return true;
}


//#pragma mark - Renga: the compositor process
//
// Renga runs HaiWay as one compositor process with a Wayland socket instead
// of X547's in-process server: libwayland (src/libs/wayland, built with
// WL_RENGA_SOCKETS) listens on $XDG_RUNTIME_DIR/wayland-0 and every client,
// native or Linux (under Renguin), connects there. HaiWay's objects keep
// their threading model: all Wayland state belongs to the "wayland" looper
// (gWaylandLooper), and window threads enter it through WaylandEnv. A poll
// thread watches libwayland's event loop and asks the looper to dispatch;
// events go out at the end of each message the looper dispatches; a window
// thread leaving WaylandEnv asks for that with a message
// (WaylandRequestFlush()).

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <sys/resource.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <MessageRunner.h>
#include <Roster.h>


static const char* kCompositorSignature
	= "application/x-vnd.Renga-WaylandCompositor";

static sem_id sDispatchDone = -1;
static int32 sFlushRequested = 0;


/*!	The looper all Wayland state belongs to. Handlers in it (the server
	handler, the clipboard watchers, the text input) send events outside a
	dispatch too; whatever any message produced goes out when it is done.
*/
class WaylandLooper: public BLooper {
public:
	WaylandLooper()
		:
		BLooper("wayland", B_DISPLAY_PRIORITY)
	{
	}

	void DispatchMessage(BMessage* message, BHandler* handler) override
	{
		// (a request made from here on gets a flush of its own)
		atomic_set(&sFlushRequested, 0);
		BLooper::DispatchMessage(message, handler);
		WaylandFlushClients();
	}
};


void
WaylandFlushClients()
{
	if (sDisplay != NULL)
		wl_display_flush_clients(sDisplay);
}


/*!	fix/wayland-flush-from-window-thread: window threads (WaylandView's
	Draw(), Pulse(), MessageReceived() inside a WaylandEnv) no longer flush
	themselves. A flush that finds a client gone destroys it
	(wl_display_flush_clients() -> wl_client_destroy()), and with it the
	surface and view that thread was inside: their teardown waits for that
	thread's own WaylandEnv (WaylandView::RemoveDescendantsAndSelf() ->
	WaylandEnv::Wait()), which lets go of the server looper in the middle of
	wl_client_destroy(); the looper's thread could then destroy the same
	client again from its dispatch, and libwayland freed its resources
	twice (runs 20261204-124810 and -141715, a Linux Chromium going away).
	Now only the server looper's thread flushes, after every message it
	dispatches; a window thread asks for one with a message, at most one
	waiting at a time.
*/
void
WaylandRequestFlush()
{
	if (atomic_test_and_set(&sFlushRequested, 1, 0) != 0)
		return;
	BMessage message(ServerHandler::flushMsg);
	// Review of PR #114: never wait for room in the looper's port. The
	// caller (~WaylandEnv) holds the server looper's lock, and the looper
	// that would empty the port needs that lock: an unbounded wait on a
	// full port could deadlock. With timeout 0 a full port fails at once.
	if (gServerMessenger.SendMessage(&message, (BHandler*)NULL, 0) == B_OK)
		return;
	// The request did not go out: the flag is cleared (the next window
	// thread asks again), and one later try is made with a one-shot
	// BMessageRunner (20 ms), so that a client waiting only on a frame
	// callback is not left without its events until something else wakes
	// the looper. The runner deletes itself after its one message.
	atomic_set(&sFlushRequested, 0);
	BMessageRunner::StartSending(gServerMessenger, &message, 20000, 1);
}


void
ServerHandler::DispatchEvents()
{
	if (sDisplay == NULL) {
		// R12: the quit already destroyed the display (Xwayland's end, or
		// a client's, woke the poll thread once more); nothing to do
		release_sem(sDispatchDone);
		return;
	}
	struct wl_event_loop* loop = wl_display_get_event_loop(sDisplay);
	wl_event_loop_dispatch(loop, 0);
	// fix/xwm-stall: X events that a synchronous reply of the window
	// manager read into xcb's queue during this dispatch (no descriptor
	// would wake the poll thread for them)
	renga_xwm_dispatch_queued();
	wl_display_flush_clients(sDisplay);
	release_sem(sDispatchDone);
}


static status_t
poll_thread(void*)
{
	struct wl_event_loop* loop = wl_display_get_event_loop(sDisplay);
	struct pollfd pollFD = { wl_event_loop_get_fd(loop), POLLIN, 0 };
	while (true) {
		if (poll(&pollFD, 1, -1) < 0) {
			if (errno == EINTR)
				continue;
			fprintf(stderr, "wayland: poll failed: %s\n", strerror(errno));
			return B_ERROR;
		}
		BMessage message(ServerHandler::dispatchMsg);
		if (gServerMessenger.SendMessage(&message) != B_OK)
			return B_OK;
		// One dispatch at a time: the looper reads everything that is
		// ready, then the next poll() waits for more.
		while (acquire_sem(sDispatchDone) == B_INTERRUPTED)
			;
	}
}


static void
create_globals(struct wl_display* display)
{
	HaikuSeatGlobal* seat {};
	Assert(HaikuShmGlobal::Create(display) != NULL);
	Assert(HaikuCompositorGlobal::Create(display) != NULL);
	Assert(HaikuSubcompositorGlobal::Create(display) != NULL);
	Assert(HaikuViewporterGlobal::Create(display) != NULL);
	HaikuOutputCreateGlobals(display);
	Assert(HaikuXdgOutputManagerGlobal::Create(display) != NULL);
	Assert(HaikuXdgDecorationManagerGlobal::Create(display) != NULL);
	Assert(HaikuFixesGlobal::Create(display) != NULL);
	Assert(HaikuFractionalScaleGlobal::Create(display) != NULL);
	Assert(HaikuIdleInhibitGlobal::Create(display) != NULL);
	Assert(HaikuCursorShapeGlobal::Create(display) != NULL);
	Assert(HaikuToplevelIconGlobal::Create(display) != NULL);
	Assert(HaikuPrimarySelectionGlobal::Create(display) != NULL);
	Assert(HaikuPointerConstraintsGlobal::Create(display) != NULL);
	Assert(HaikuRelativePointerGlobal::Create(display) != NULL);
	Assert(HaikuActivationGlobal::Create(display) != NULL);
	Assert(HaikuDataDeviceManagerGlobal::Create(display) != NULL);
	Assert(HaikuDmabufGlobal::Create(display) != NULL);
	HaikuSyncobjManagerGlobal::Create(display);
		// none without /dev/syncobj (an image without the module)
	Assert((seat = HaikuSeatGlobal::Create(display)) != NULL);
	Assert(HaikuTextInputGlobal::Create(display, seat) != NULL);
	Assert(HaikuXdgShell::Create(display) != NULL);
	Assert(HaikuServerDecorationManagerGlobal::Create(display) != NULL);
		// Renga (A-10): the server decoration interface GTK 3 uses
}


/*!	Renga (#134 review): every wl_shm pool keeps its descriptor open, and
	Haiku's default table has 256 slots, so a few busy clients (Xwayland)
	could use them all up: then no descriptor can be received, and clients
	die with "file descriptor expected". The compositor (and Xwayland, which
	inherits it) gets up to kDescriptorLimit, bounded by the hard limit;
	HaikuShm.cpp limits the pools of each client.
*/
static void
raise_descriptor_limit()
{
	const rlim_t kDescriptorLimit = 4096;
	struct rlimit limit;
	if (getrlimit(RLIMIT_NOFILE, &limit) != 0
		|| limit.rlim_cur >= kDescriptorLimit) {
		return;
	}
	rlim_t wanted = kDescriptorLimit;
	if (limit.rlim_max != RLIM_INFINITY && wanted > limit.rlim_max)
		wanted = limit.rlim_max;
	if (wanted <= limit.rlim_cur)
		return;
	limit.rlim_cur = wanted;
	if (setrlimit(RLIMIT_NOFILE, &limit) != 0) {
		fprintf(stderr, "wayland: cannot raise the descriptor limit to %d: "
			"%s\n", (int)wanted, strerror(errno));
	}
}


int
main(int argc, char** argv)
{
	// The socket's directory, as XDG_RUNTIME_DIR names it for clients
	// (SetupEnvironment sets it); private to the user.
	// fix/xdg-runtime-private: by default the user's own
	// /boot/system/var/run/user/<uid> (RuntimeDirectory.h), made safely;
	// one named in the environment is checked the same way. A directory
	// that is a link, or someone else's, is refused: the socket is never
	// made there.
	char runtime[B_PATH_NAME_LENGTH];
	char reason[128] = "";
	const char* runtimeDir = getenv("XDG_RUNTIME_DIR");
	status_t status;
	if (runtimeDir == NULL || runtimeDir[0] == '\0') {
		status = make_runtime_directory(runtime, sizeof(runtime), reason,
			sizeof(reason));
		runtimeDir = runtime;
		setenv("XDG_RUNTIME_DIR", runtimeDir, 1);
	} else {
		if (mkdir(runtimeDir, 0700) != 0 && errno != EEXIST) {
			fprintf(stderr, "wayland: cannot create %s: %s\n", runtimeDir,
				strerror(errno));
			return 1;
		}
		status = check_runtime_directory(runtimeDir, reason, sizeof(reason));
	}
	if (status != B_OK) {
		// review of PR #121 (D): why, in the system log too
		fprintf(stderr, "wayland: refusing the runtime directory %s: %s\n",
			runtimeDir, reason);
		debug_printf("wayland: refusing the runtime directory %s: %s\n",
			runtimeDir, reason);
		return 1;
	}

	// A client that disappears must not end the compositor.
	signal(SIGPIPE, SIG_IGN);

	raise_descriptor_limit();

	Application* application = new Application(kCompositorSignature);

	gWaylandLooper = new WaylandLooper();
	gWaylandLooper->AddHandler(&gServerHandler);
	gServerMessenger.SetTo(&gServerHandler);

	sDisplay = wl_display_create();
	if (sDisplay == NULL) {
		fprintf(stderr, "wayland: cannot create the display\n");
		return 1;
	}
	const char* socketName = argc > 1 ? argv[1] : "wayland-0";
	if (wl_display_add_socket(sDisplay, socketName) != 0) {
		fprintf(stderr, "wayland: cannot listen on %s/%s: %s\n", runtimeDir,
			socketName, strerror(errno));
		return 1;
	}
	create_globals(sDisplay);
	fprintf(stderr, "wayland: listening on %s/%s\n", runtimeDir,
		socketName);
	// Renga (R12): X11 programs, Xwayland on demand
	XWaylandInit(sDisplay, runtimeDir);

	gWaylandLooper->Run();

	sDispatchDone = create_sem(0, "wayland dispatch");
	thread_id poller = spawn_thread(poll_thread, "wayland poll",
		B_DISPLAY_PRIORITY, NULL);
	resume_thread(poller);

	// Renga: screens that come and go (wl_output hot-plug), every 2 s.
	BMessage checkScreens(ServerHandler::checkScreensMsg);
	BMessageRunner screenRunner(gServerMessenger, &checkScreens, 2000000);

	application->Run();

	// Quit: no more clients; the socket and its lock file go away.
	gWaylandLooper->Lock();
	XWaylandShutdown();
	wl_display_destroy_clients(sDisplay);
	wl_display_destroy(sDisplay);
	sDisplay = NULL;
	gWaylandLooper->Quit();
	delete application;
	return 0;
}
