/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	Batch 18 R12b: the Haiku clipboard's side of the X CLIPBOARD bridge
	(see xwm/RengaXwmSelection.c). Text only, as "text/plain" in the
	clipboard, UTF-8.

	- An X client copied: its text arrives on a pipe (the ported
	  incoming.c writes it), read on the Wayland event loop, at most
	  16 MiB, and committed to the clipboard with a mark, so that the
	  watcher here does not offer it back to X.
	- The clipboard changed otherwise: X is offered a source; when an X
	  client pastes, the clipboard's text is written to the pipe the
	  ported outgoing.c reads, from memory on the event loop without
	  blocking (review of #134).
*/


#include "xwm/renga-xwm.h"

#include "WaylandServer.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <AutoLocker.h>
#include <Clipboard.h>
#include <Handler.h>
#include <Looper.h>
#include <Message.h>
#include <Messenger.h>
#include <OS.h>

#include <wayland-server-core.h>

#include <string>


static const char* kStampField = "renga:xwm-clipboard";
static const size_t kMaxText = 16 * 1024 * 1024;

static struct wl_display* sDisplay = NULL;
static int64 sStamp = 0;
	// the mark of the last entry the window manager committed


//! Whether the clipboard's entry is the window manager's own
static bool
own_entry(BMessage* data)
{
	int64 stamp;
	return data != NULL && data->FindInt64(kStampField, &stamp) == B_OK
		&& stamp == sStamp;
}


class ClipboardWatcher: public BHandler {
public:
	ClipboardWatcher()
		:
		BHandler("xwm clipboard")
	{
	}

	void MessageReceived(BMessage* message) override
	{
		if (message->what != B_CLIPBOARD_CHANGED) {
			BHandler::MessageReceived(message);
			return;
		}
		Check();
	}

	static void Check()
	{
		bool hasText = false;
		{
			AutoLocker<BClipboard> clipboard(be_clipboard);
			if (!clipboard.IsLocked())
				return;
			BMessage* data = be_clipboard->Data();
			if (own_entry(data))
				return;
			const void* text;
			ssize_t size;
			hasText = data != NULL && data->FindData("text/plain",
				B_MIME_TYPE, &text, &size) == B_OK && size > 0;
		}
		renga_xwm_clipboard_changed(hasText);
	}
};


extern BLooper* gWaylandLooper;

static ClipboardWatcher* sWatcher = NULL;


extern "C" void
RengaXwmClipboardStart(struct wl_display* display)
{
	sDisplay = display;
	if (sWatcher != NULL)
		return;
	sWatcher = new ClipboardWatcher();
	if (gWaylandLooper->Lock()) {
		gWaylandLooper->AddHandler(sWatcher);
		gWaylandLooper->Unlock();
	}
	be_clipboard->StartWatching(BMessenger(sWatcher));
	ClipboardWatcher::Check();
}


// #pragma mark - X to Haiku


struct Receive {
	int fd;
	struct wl_event_source* source;
	std::string text;
};


static void
commit(const std::string& text)
{
	AutoLocker<BClipboard> clipboard(be_clipboard);
	if (!clipboard.IsLocked() || be_clipboard->Clear() != B_OK)
		return;
	BMessage* data = be_clipboard->Data();
	if (data == NULL)
		return;
	data->AddData("text/plain", B_MIME_TYPE, text.data(), text.size());
	data->AddInt64(kStampField, ++sStamp);
	be_clipboard->Commit();
}


static void
end_receive(Receive* receive)
{
	wl_event_source_remove(receive->source);
	close(receive->fd);
	delete receive;
}


static int
on_receive(int fd, uint32_t mask, void* data)
{
	Receive* receive = (Receive*)data;
	char buffer[16384];
	for (;;) {
		ssize_t bytes = read(fd, buffer, sizeof(buffer));
		if (bytes > 0) {
			if (receive->text.size() + bytes > kMaxText) {
				// review of #134: the transfer is cancelled at the cap
				// (closing the pipe ends it on the X side), not drained
				fprintf(stderr, "wayland: xwm: X clipboard text over 16 MiB, "
					"not taken\n");
				end_receive(receive);
				return 0;
			}
			receive->text.append(buffer, bytes);
			continue;
		}
		if (bytes < 0 && (errno == EAGAIN || errno == EWOULDBLOCK
				|| errno == EINTR)) {
			return 0;
		}
		break;
	}
	// the end (or an error): the text goes to the clipboard
	if (!receive->text.empty())
		commit(receive->text);
	end_receive(receive);
	return 0;
}


extern "C" void
RengaXwmClipboardReceive(int fd)
{
	if (sDisplay == NULL) {
		close(fd);
		return;
	}
	fcntl(fd, F_SETFD, FD_CLOEXEC);
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
	Receive* receive = new(std::nothrow) Receive{fd, NULL, {}};
	if (receive == NULL) {
		close(fd);
		return;
	}
	receive->source = wl_event_loop_add_fd(
		wl_display_get_event_loop(sDisplay), fd,
		WL_EVENT_READABLE | WL_EVENT_HANGUP, on_receive, receive);
	if (receive->source == NULL) {
		close(fd);
		delete receive;
	}
}


// #pragma mark - Haiku to X


struct Send {
	int fd;
	struct wl_event_source* source;
	std::string text;
	size_t done;
};


static void
end_send(Send* send)
{
	if (send->source != NULL)
		wl_event_source_remove(send->source);
	close(send->fd);
	delete send;
}


/*!	review of #134: written from memory on the event loop, without
	blocking: the pipe is non-blocking; when the reader is gone (the paste
	ended or timed out), the write fails (EPIPE, SIGPIPE is ignored) and
	this ends too
*/
static int
on_send(int fd, uint32_t mask, void* data)
{
	Send* send = (Send*)data;
	while (send->done < send->text.size()) {
		ssize_t bytes = write(fd, send->text.data() + send->done,
			send->text.size() - send->done);
		if (bytes > 0) {
			send->done += bytes;
			continue;
		}
		if (bytes < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			return 0;
		if (bytes < 0 && errno == EINTR)
			continue;
		break;
	}
	end_send(send);
	return 0;
}


extern "C" void
RengaXwmClipboardSend(int fd)
{
	Send* send = new(std::nothrow) Send{fd, NULL, {}, 0};
	if (send == NULL || sDisplay == NULL) {
		close(fd);
		delete send;
		return;
	}
	{
		AutoLocker<BClipboard> clipboard(be_clipboard);
		if (clipboard.IsLocked()) {
			BMessage* data = be_clipboard->Data();
			const void* text;
			ssize_t size;
			if (data != NULL && data->FindData("text/plain", B_MIME_TYPE,
					&text, &size) == B_OK && size > 0) {
				send->text.assign((const char*)text, size);
			}
		}
	}
	fcntl(fd, F_SETFD, FD_CLOEXEC);
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
	send->source = wl_event_loop_add_fd(wl_display_get_event_loop(sDisplay),
		fd, WL_EVENT_WRITABLE, on_send, send);
	if (send->source == NULL)
		end_send(send);
}
