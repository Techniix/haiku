/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	Batch 18 R12: X11 programs through Xwayland, X.Org's X server as a
	Wayland client (RengaPorts' xwayland package), started on demand.

	- One X server per user, display 0, its socket only in the user's
	  private runtime directory: <runtime>/X0, mode 0600. No abstract
	  socket and no TCP: Xwayland gets the listening socket (-listenfd)
	  and "-nolisten tcp"; the package is built without the local
	  (abstract) transport.
	- Clients find it as DISPLAY=<runtime>/X0 (libxcb 1.17 takes a socket
	  path) with XAUTHORITY=<runtime>/Xauthority (SetupEnvironment, the
	  linux command).
	- Every compositor start has a fresh MIT-MAGIC-COOKIE-1
	  (getentropy()), written to <runtime>/Xauthority, 0600, made with
	  O_EXCL|O_NOFOLLOW in the checked runtime directory and moved into
	  place before the socket is made. Xwayland gets it with -auth, so a
	  client without the cookie is refused. It stays the same across
	  Xwayland's restarts (review of #132): a client that read it just
	  before Xwayland's idle exit still gets in; the socket's 0600 in the
	  0700 directory is the boundary.
	- The compositor listens; on the first connection it starts Xwayland
	  (-rootless -terminate 10: it ends 10 s after its last client) with
	  the listening socket and a Wayland connection of its own
	  (WAYLAND_SOCKET). While it runs, the compositor does not watch the
	  socket; when it ends, it does again. At most 3 starts a minute;
	  beyond that, connections are refused until the oldest of the three
	  is a minute old (a syslog line).
	- Setting "xwayland" in ~/config/settings/Renga/wayland, switched in
	  the Screen preferences: off, the socket is not made and DISPLAY is
	  not set. On by default since R12b, which added the X window manager
	  (xwm/, RengaXwmWindow.cpp): X windows show as Renga windows.

	The window manager (XWM: decorations, titles, menus), the clipboard and
	HiDPI are R12b.
*/


#include "XWayland.h"

#include "WaylandServer.h"
#include "xwm/renga-xwm.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <vector>

#include <FindDirectory.h>
#include <OS.h>
#include <Path.h>
#include <driver_settings.h>

#include <wayland-server-core.h>


static const char* kXwayland = "/boot/system/bin/Xwayland";
static const int kMaxStarts = 3;
static const bigtime_t kStartWindow = 60000000;	// 60 s

static struct wl_display* sDisplay = NULL;
static struct wl_event_source* sSource = NULL;
static int sListenFD = -1;
static pid_t sChild = -1;
static bool sLimitLogged = false;
static bigtime_t sStarts[kMaxStarts];
static int sStartCount = 0;
static int sStartNext = 0;
static char sRuntime[B_PATH_NAME_LENGTH];
static char sSocketPath[B_PATH_NAME_LENGTH];
static char sAuthPath[B_PATH_NAME_LENGTH];
static int sWmFD = -1;
	// R12b: the window manager's end of Xwayland's -wm socket, until ready
static struct wl_event_source* sReadySource = NULL;
static int sReadyFD = -1;
	// R12b: -displayfd: Xwayland writes its display number when it is ready


/*!	The "xwayland" setting of ~/config/settings/Renga/wayland: on unless
	it says "xwayland false" (R12b: on by default with the X window
	manager)
*/
static bool
xwayland_enabled()
{
	BPath path;
	if (find_directory(B_USER_SETTINGS_DIRECTORY, &path) != B_OK
		|| path.Append("Renga/wayland") != B_OK) {
		return true;
	}
	void* handle = load_driver_settings(path.Path());
	if (handle == NULL)
		return true;
	bool enabled = get_driver_boolean_parameter(handle, "xwayland", true,
		true);
	unload_driver_settings(handle);
	return enabled;
}


static void
put16(char*& out, uint16 value)
{
	// Xauthority's fields are big-endian
	*out++ = (char)(value >> 8);
	*out++ = (char)(value & 0xff);
}


static void
put_field(char*& out, const void* data, uint16 length)
{
	put16(out, length);
	memcpy(out, data, length);
	out += length;
}


/*!	A fresh MIT-MAGIC-COOKIE-1 in <runtime>/Xauthority: written to a new
	file (O_CREAT|O_EXCL|O_NOFOLLOW, 0600) in the runtime directory, then
	renamed over the old one, so a reader never sees half a file and no
	link is followed. One FamilyWild entry for display 0: a client with a
	path-form DISPLAY (libxcb asks for display 0, any address) matches it.
*/
static bool
write_cookie()
{
	uint8 cookie[16];
	if (getentropy(cookie, sizeof(cookie)) != 0) {
		fprintf(stderr, "wayland: XWayland: no random cookie: %s\n",
			strerror(errno));
		return false;
	}
	static const char kName[] = "MIT-MAGIC-COOKIE-1";
	char record[2 + 2 + 2 + 1 + 2 + sizeof(kName) - 1 + 2 + sizeof(cookie)];
	char* out = record;
	put16(out, 0xffff);					// FamilyWild
	put_field(out, "", 0);				// address (any)
	put_field(out, "0", 1);				// display number
	put_field(out, kName, sizeof(kName) - 1);
	put_field(out, cookie, sizeof(cookie));

	char temporary[B_PATH_NAME_LENGTH];
	if (snprintf(temporary, sizeof(temporary), "%s/.Xauthority-new",
			sRuntime) >= (int)sizeof(temporary)) {
		return false;
	}
	unlink(temporary);
	int fd = open(temporary, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW
		| O_CLOEXEC, 0600);
	if (fd < 0) {
		fprintf(stderr, "wayland: XWayland: cannot write %s: %s\n", temporary,
			strerror(errno));
		return false;
	}
	bool written = write(fd, record, out - record) == out - record;
	close(fd);
	if (!written || rename(temporary, sAuthPath) != 0) {
		unlink(temporary);
		fprintf(stderr, "wayland: XWayland: cannot write %s\n", sAuthPath);
		return false;
	}
	return true;
}


//! The listening socket <runtime>/X0, 0600; a stale one of ours goes first
static int
make_socket()
{
	struct stat st;
	if (lstat(sSocketPath, &st) == 0) {
		if (!S_ISSOCK(st.st_mode) || st.st_uid != getuid()) {
			fprintf(stderr, "wayland: XWayland: %s is not our socket\n",
				sSocketPath);
			return -1;
		}
		unlink(sSocketPath);
	}
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;
	fcntl(fd, F_SETFD, FD_CLOEXEC);
	struct sockaddr_un address;
	memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	strlcpy(address.sun_path, sSocketPath, sizeof(address.sun_path));
	if (bind(fd, (struct sockaddr*)&address, sizeof(address)) != 0
		|| chmod(sSocketPath, 0600) != 0 || listen(fd, 16) != 0) {
		fprintf(stderr, "wayland: XWayland: cannot listen on %s: %s\n",
			sSocketPath, strerror(errno));
		close(fd);
		unlink(sSocketPath);
		return -1;
	}
	return fd;
}


static status_t
wait_thread(void* data)
{
	pid_t pid = (pid_t)(addr_t)data;
	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	BMessage message(ServerHandler::xwaylandExitedMsg);
	message.AddInt32("status", status);
	gServerMessenger.SendMessage(&message);
	return B_OK;
}


/*!	R12b: Xwayland wrote its display number to -displayfd: it is ready,
	and the window manager connects (before, xcb's connection setup would
	block the compositor while Xwayland waits for it)
*/
static int
on_ready(int fd, uint32_t mask, void*)
{
	char text[16];
	ssize_t bytes = read(fd, text, sizeof(text));
	wl_event_source_remove(sReadySource);
	sReadySource = NULL;
	close(fd);
	sReadyFD = -1;
	int wmFD = sWmFD;
	sWmFD = -1;
	if (bytes <= 0 || wmFD < 0) {
		if (wmFD >= 0)
			close(wmFD);
		return 0;
	}
	if (!renga_xwm_start(wmFD))
		fprintf(stderr, "wayland: XWayland: no window manager\n");
	return 0;
}


static void
forget_ready()
{
	if (sReadySource != NULL) {
		wl_event_source_remove(sReadySource);
		sReadySource = NULL;
	}
	if (sReadyFD >= 0) {
		close(sReadyFD);
		sReadyFD = -1;
	}
	if (sWmFD >= 0) {
		close(sWmFD);
		sWmFD = -1;
	}
}


//! Whether another start fits the limit (3 a minute); counts it if so
static bool
take_start()
{
	bigtime_t now = system_time();
	int recent = 0;
	for (int i = 0; i < sStartCount; i++) {
		if (now - sStarts[i] < kStartWindow)
			recent++;
	}
	if (recent >= kMaxStarts) {
		if (!sLimitLogged) {
			sLimitLogged = true;
			fprintf(stderr, "wayland: XWayland: %d starts within a minute; "
				"refusing X11 connections for now\n", recent);
			debug_printf("wayland: XWayland: %d starts within a minute; "
				"refusing X11 connections for now\n", recent);
		}
		return false;
	}
	sLimitLogged = false;
	sStarts[sStartNext] = now;
	sStartNext = (sStartNext + 1) % kMaxStarts;
	if (sStartCount < kMaxStarts)
		sStartCount++;
	return true;
}


/*!	Renga harness (wayland_test xwayland_map_after_start, fix/xwm-stall):
	forgets the starts counted, so a test may start Xwayland more often
	than the crash-loop limit allows. WaylandServer.cpp allows it only on
	harness images.
*/
void
XWaylandResetStartLimit()
{
	sStartCount = 0;
	sStartNext = 0;
	sLimitLogged = false;
}


/*!	Starts Xwayland for the connection waiting on the socket. Everything
	the child needs (arguments, environment) is made before fork(): in a
	multi-threaded process the child may only make async-signal-safe
	calls. It closes every descriptor above 2 except the two it passes on,
	so none another thread opened without FD_CLOEXEC yet reaches
	Xwayland (review of #132).
*/
static void
start_xwayland()
{
	if (!take_start())
		return;

	int wayland[2];
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, wayland) != 0)
		return;
	fcntl(wayland[0], F_SETFD, FD_CLOEXEC);
	// R12b: the window manager's X connection, and Xwayland's ready signal
	int wm[2], ready[2];
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, wm) != 0) {
		close(wayland[0]);
		close(wayland[1]);
		return;
	}
	if (pipe(ready) != 0) {
		close(wayland[0]);
		close(wayland[1]);
		close(wm[0]);
		close(wm[1]);
		return;
	}
	fcntl(wm[0], F_SETFD, FD_CLOEXEC);
	fcntl(ready[0], F_SETFD, FD_CLOEXEC);

	char listenText[16], waylandText[32], wmText[16], readyText[16];
	snprintf(listenText, sizeof(listenText), "%d", sListenFD);
	snprintf(waylandText, sizeof(waylandText), "WAYLAND_SOCKET=%d",
		wayland[1]);
	snprintf(wmText, sizeof(wmText), "%d", wm[1]);
	snprintf(readyText, sizeof(readyText), "%d", ready[1]);
	const char* arguments[] = {"Xwayland", ":0", "-rootless", "-terminate",
		"10", "-listenfd", listenText, "-wm", wmText, "-displayfd", readyText,
		"-auth", sAuthPath, "-nolisten", "tcp", NULL};
	std::vector<const char*> environment;
	for (char** variable = environ; *variable != NULL; variable++) {
		if (strncmp(*variable, "WAYLAND_SOCKET=", 15) == 0
			|| strncmp(*variable, "WAYLAND_DISPLAY=", 16) == 0
			|| strncmp(*variable, "DISPLAY=", 8) == 0) {
			continue;
		}
		environment.push_back(*variable);
	}
	environment.push_back(waylandText);
	environment.push_back(NULL);
	int maxFD = getdtablesize();
	int keepListen = sListenFD;
	int keepWayland = wayland[1];
	int keepWm = wm[1];
	int keepReady = ready[1];

	struct wl_client* client = wl_client_create(sDisplay, wayland[0]);
	if (client == NULL) {
		close(wayland[0]);
		close(wayland[1]);
		close(wm[0]);
		close(wm[1]);
		close(ready[0]);
		close(ready[1]);
		return;
	}
	// before Xwayland's first request: its surfaces go to the window
	// manager, and only it may bind xwayland_shell_v1
	renga_xwm_set_client(client);
	pid_t pid = fork();
	if (pid == 0) {
		// the child: only the listening socket and its Wayland end
		for (int fd = 3; fd < maxFD; fd++) {
			if (fd != keepListen && fd != keepWayland && fd != keepWm
				&& fd != keepReady) {
				close(fd);
			}
		}
		fcntl(keepListen, F_SETFD, 0);
		fcntl(keepWayland, F_SETFD, 0);
		fcntl(keepWm, F_SETFD, 0);
		fcntl(keepReady, F_SETFD, 0);
		struct sigaction action = {};
		action.sa_handler = SIG_DFL;
		sigaction(SIGPIPE, &action, NULL);
		execve(kXwayland, (char* const*)arguments,
			(char* const*)environment.data());
		_exit(127);
	}
	close(wayland[1]);
	close(wm[1]);
	close(ready[1]);
	if (pid < 0) {
		fprintf(stderr, "wayland: XWayland: fork: %s\n", strerror(errno));
		close(wm[0]);
		close(ready[0]);
		return;
	}
	thread_id waiter = spawn_thread(wait_thread, "xwayland wait",
		B_LOW_PRIORITY, (void*)(addr_t)pid);
	if (waiter < 0 || resume_thread(waiter) != B_OK) {
		// nobody would reap it or hear of its end (review of #132)
		fprintf(stderr, "wayland: XWayland: no waiter thread: %s\n",
			strerror(waiter < 0 ? waiter : B_ERROR));
		kill(pid, SIGKILL);
		while (waitpid(pid, NULL, 0) < 0 && errno == EINTR)
			;
		close(wm[0]);
		close(ready[0]);
		return;
	}
	sChild = pid;
	forget_ready();
	sWmFD = wm[0];
	sReadyFD = ready[0];
	sReadySource = wl_event_loop_add_fd(wl_display_get_event_loop(sDisplay),
		ready[0], WL_EVENT_READABLE | WL_EVENT_HANGUP, on_ready, NULL);
	// Xwayland accepts on the socket now; the compositor stops watching it
	wl_event_source_fd_update(sSource, 0);
}


static int
on_connection(int fd, uint32_t mask, void*)
{
	if (sChild > 0)
		return 0;
	start_xwayland();
	if (sChild <= 0) {
		// not started (the limit, or an error): refuse the connection
		// rather than leave the client waiting, and the next one is tried
		// afresh
		int client = accept(fd, NULL, NULL);
		if (client >= 0)
			close(client);
	}
	return 0;
}


void
XWaylandInit(struct wl_display* display, const char* runtimeDir)
{
	sDisplay = display;
	if (!xwayland_enabled()) {
		fprintf(stderr, "wayland: XWayland off (setting)\n");
		return;
	}
	if (access(kXwayland, X_OK) != 0) {
		fprintf(stderr, "wayland: XWayland: %s is not installed\n",
			kXwayland);
		return;
	}
	if (!renga_xwm_init(display)) {
		fprintf(stderr, "wayland: XWayland: no window manager\n");
		return;
	}
	RengaXwmClipboardStart(display);
	strlcpy(sRuntime, runtimeDir, sizeof(sRuntime));
	snprintf(sSocketPath, sizeof(sSocketPath), "%s/X0", runtimeDir);
	snprintf(sAuthPath, sizeof(sAuthPath), "%s/Xauthority", runtimeDir);
	if (!write_cookie())
		return;
	sListenFD = make_socket();
	if (sListenFD < 0)
		return;
	struct wl_event_loop* loop = wl_display_get_event_loop(display);
	sSource = wl_event_loop_add_fd(loop, sListenFD, WL_EVENT_READABLE,
		on_connection, NULL);
	fprintf(stderr, "wayland: XWayland on demand at %s\n", sSocketPath);
}


void
XWaylandExited(int status)
{
	sChild = -1;
	if (sListenFD < 0)
		return;	// after XWaylandShutdown(): the display may be gone
	// R12b: the window manager goes with it
	forget_ready();
	renga_xwm_stop();
	renga_xwm_set_client(NULL);
	if (WIFEXITED(status) && WEXITSTATUS(status) == 127) {
		fprintf(stderr, "wayland: XWayland: %s could not be run\n",
			kXwayland);
	}
	if (sSource != NULL)
		wl_event_source_fd_update(sSource, WL_EVENT_READABLE);
}


void
XWaylandShutdown()
{
	forget_ready();
	renga_xwm_stop();
	renga_xwm_set_client(NULL);
	if (sChild > 0)
		kill(sChild, SIGTERM);
	if (sSource != NULL)
		wl_event_source_remove(sSource);
	sSource = NULL;
	if (sListenFD >= 0) {
		close(sListenFD);
		unlink(sSocketPath);
		unlink(sAuthPath);
	}
	sListenFD = -1;
}
