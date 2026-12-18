/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	RenkuOS #1017: the default video input follows a camera that goes away
	and comes back.

	media_server's default manager kept the node id of a default video
	input after the node was released (a camera unplugged), and only looks
	for a new one while there is none, so the camera never became the
	default again until the media services were restarted.

	QEMU has no camera, so this program registers a stand-in: a minimal
	buffer producer with one raw video output that calls itself a
	physical input (AddNodeKind(B_PHYSICAL_INPUT)), as usb_webcam's node
	does. The defaults rescan takes it as the video input; deleting it
	stands for the unplug (media_addon_server releases an unplugged
	camera's node); a new one stands for the camera that is back. After
	each step the program asks media_server for a rescan
	(SERVER_RESCAN_DEFAULTS, which media_addon_server sends when flavors
	change) and reads the default. (The virtual camera add-on cannot
	stand in: its node does not mark itself a physical input.)
*/


#include <Application.h>
#include <BufferProducer.h>
#include <MediaAddOn.h>
#include <MediaRoster.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <DataExchange.h>
#include <ServerInterface.h>


#define SUITE "media_video_default"

static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[400];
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


//!	The default video input's node id, or -1 (none, or a node that is gone).
static media_node_id
video_input()
{
	media_node node;
	if (BMediaRoster::Roster()->GetVideoInput(&node) != B_OK)
		return -1;
	media_node_id id = node.node;
	BMediaRoster::Roster()->ReleaseNode(node);
	return id;
}


//!	Asks for a defaults rescan and waits until it is done (it runs in its
//	own thread in media_server).
static void
rescan()
{
	server_rescan_defaults_command command;
	BPrivate::media::dataexchange::SendToServer(SERVER_RESCAN_DEFAULTS,
		&command, sizeof(command));
	snooze(1500000);
}


/*!	A camera as far as the default manager can tell: a physical input
	that produces raw video. It never sends a buffer.
*/
class StandInCamera : public BBufferProducer {
public:
	StandInCamera()
		:
		BMediaNode("Renga stand-in camera"),
		BBufferProducer(B_MEDIA_RAW_VIDEO)
	{
		AddNodeKind(B_PHYSICAL_INPUT);
		fOutput.format.type = B_MEDIA_RAW_VIDEO;
		fOutput.format.u.raw_video = media_raw_video_format::wildcard;
		fOutput.destination = media_destination::null;
		strlcpy(fOutput.name, "video", sizeof(fOutput.name));
	}

	virtual BMediaAddOn* AddOn(int32* _internalID) const
	{
		return NULL;
	}

	virtual void NodeRegistered()
	{
		fOutput.node = Node();
		fOutput.source.port = ControlPort();
		fOutput.source.id = 0;
	}

	virtual status_t FormatSuggestionRequested(media_type type,
		int32 quality, media_format* format)
	{
		*format = fOutput.format;
		return B_OK;
	}

	virtual status_t FormatProposal(const media_source& output,
		media_format* format)
	{
		return B_MEDIA_BAD_FORMAT;
	}

	virtual status_t FormatChangeRequested(const media_source& source,
		const media_destination& destination, media_format* format,
		int32* _deprecated)
	{
		return B_ERROR;
	}

	virtual status_t GetNextOutput(int32* cookie, media_output* _output)
	{
		if (*cookie != 0)
			return B_BAD_INDEX;
		*_output = fOutput;
		(*cookie)++;
		return B_OK;
	}

	virtual status_t DisposeOutputCookie(int32 cookie)
	{
		return B_OK;
	}

	virtual status_t SetBufferGroup(const media_source& source,
		BBufferGroup* group)
	{
		return B_ERROR;
	}

	virtual status_t PrepareToConnect(const media_source& what,
		const media_destination& where, media_format* format,
		media_source* _source, char* _name)
	{
		return B_ERROR;
	}

	virtual void Connect(status_t error, const media_source& source,
		const media_destination& destination, const media_format& format,
		char* ioName)
	{
	}

	virtual void Disconnect(const media_source& what,
		const media_destination& where)
	{
	}

	virtual void LateNoticeReceived(const media_source& what,
		bigtime_t howMuch, bigtime_t performanceTime)
	{
	}

	virtual void EnableOutput(const media_source& what, bool enabled,
		int32* _deprecated)
	{
	}

private:
	media_output	fOutput;
};


//!	Registers a new stand-in camera; NULL if that failed.
static StandInCamera*
plug_in(status_t* _status)
{
	StandInCamera* camera = new StandInCamera();
	*_status = BMediaRoster::Roster()->RegisterNode(camera);
	if (*_status != B_OK) {
		camera->Release();
		return NULL;
	}
	return camera;
}


//!	Unregisters and deletes it, as an unplugged camera's node goes.
static void
unplug(StandInCamera* camera)
{
	BMediaRoster::Roster()->UnregisterNode(camera);
	camera->Release();
	snooze(500000);
}


int
main()
{
	BApplication app("application/x-vnd.Renga-media-video-default-test");
	printf("CE-SUITE %s START\n", SUITE);
	BMediaRoster* roster = BMediaRoster::Roster();
	if (roster == NULL) {
		report("roster", false, "no media roster");
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return 1;
	}

	rescan();
	media_node_id before = video_input();
	if (before >= 0) {
		// another video input is live: the stand-in would not be taken
		printf("CE-INFO %s: a default video input exists already (node %"
			B_PRId32 "); the test needs none\n", SUITE, before);
	}

	status_t status;
	StandInCamera* first = plug_in(&status);
	media_node_id firstID = first != NULL ? first->Node().node : -1;
	rescan();
	media_node_id taken = video_input();
	report("camera_taken", first != NULL && before < 0 && taken == firstID,
		"stand-in camera node %" B_PRId32 " (%s), default video input %"
		B_PRId32 " (before: %" B_PRId32 ")", firstID, strerror(status),
		taken, before);
	if (first == NULL) {
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return 1;
	}

	unplug(first);
	rescan();
	media_node_id gone = video_input();
	report("camera_gone", gone != firstID,
		"after node %" B_PRId32 " went the default video input is %" B_PRId32
		" (want not the gone node)", firstID, gone);

	StandInCamera* second = plug_in(&status);
	media_node_id secondID = second != NULL ? second->Node().node : -1;
	rescan();
	media_node_id back = video_input();
	report("camera_back", second != NULL && back == secondID,
		"new node %" B_PRId32 " (%s), default video input %" B_PRId32
		" (want the new node; the gone one was %" B_PRId32 ")", secondID,
		strerror(status), back, firstID);
	if (second != NULL)
		unplug(second);
	rescan();

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
