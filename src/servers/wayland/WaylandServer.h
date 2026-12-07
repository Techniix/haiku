#pragma once

#include <Handler.h>
#include <Messenger.h>


class ServerHandler: public BHandler {
public:
	enum {
		closureSendMsg = 1,
		dispatchMsg = 'wldp',	// Renga: the socket event loop has work
		checkScreensMsg = 'wlsc',	// Renga: screens added, removed, changed
		pushClientsMsg = 'wlcl',	// Renga: send the client list to Deskbar
		flushMsg = 'wlfl',	// Renga: a window thread queued events
		xwaylandExitedMsg = 'wlxx',	// Renga (R12): Xwayland ended
		xwmShowPopupsMsg = 'wlxp',	// Renga (R12b): show held-back X popups
	};

	ServerHandler();
	virtual ~ServerHandler() = default;

	void MessageReceived(BMessage *msg) final;

private:
	void DispatchEvents();
};


extern ServerHandler gServerHandler;
extern BMessenger gServerMessenger;


// Renga: sends the events queued for every client (socket mode). Called
// with the server looper locked, on the server looper's own thread: after
// each message it dispatches (WaylandLooper::DispatchMessage()).
void WaylandFlushClients();

// Renga (fix/wayland-flush-from-window-thread): a window thread leaving its
// WaylandEnv asks the server looper to flush, once until it has; it never
// flushes itself (a flush can destroy a client whose window that thread is
// in, see WaylandServer.cpp).
void WaylandRequestFlush();
