/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	RenkuOS #757: a recording keeps 200 ms of buffers.

	multi_audio sent each recording from a pool sized by its consumer's
	latency plus one buffer. BMediaRecorder declares no latency, so that
	was two buffers, and the application had to return from its data hook
	within a buffer period. An application that writes to disk from its
	hook does not do that under load (Renku measured writes that blocked for
	20 to 80 ms every 3 s), and every time it stalled, the next recorded
	buffer had nowhere to go and was lost.

	This program records a physical audio input with BMediaRecorder and
	stalls its hook once, for 120 ms, as such a write would. (In QEMU only
	the second virtio sound card's input is fed, so it takes the first
	input that delivers buffers.) The buffers recorded meanwhile must all be
	waiting when the hook returns: with the pool covering 200 ms there is
	room for them, a pool of two has none.
*/


#include <Application.h>
#include <MediaAddOn.h>
#include <MediaRecorder.h>
#include <MediaRoster.h>
#include <String.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <vector>

#include <AudioStreamControl.h>


#define SUITE "media_record_pool"

static int sFailures = 0;

// longer than two buffers, shorter than the 200 ms the pool covers
static const bigtime_t kStall = 120000;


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


struct Recording {
	std::vector<bigtime_t>	starts;
	bigtime_t				firstCall;
	bigtime_t				stallEnd;
	int32					waiting;
	bool					stalled;
};


static void
record_buffer(void* cookie, bigtime_t timestamp, void*, size_t,
	const media_format&)
{
	// the buffer's start time
	Recording* recording = (Recording*)cookie;
	recording->starts.push_back(timestamp);
	bigtime_t now = system_time();
	if (recording->firstCall == 0)
		recording->firstCall = now;
	// the ones that waited come at once, new ones a period (21 ms) apart
	if (recording->stalled && now - recording->stallEnd < 10000)
		recording->waiting++;
	// once the recording runs steadily: a write that blocks
	if (!recording->stalled && now - recording->firstCall > 500000) {
		recording->stalled = true;
		snooze(kStall);
		recording->stallEnd = system_time();
	}
}


//!	Records \a node for 1.5 s, the hook stalling once.
static status_t
record_once(const media_node& node, Recording& recording,
	media_format& format)
{
	recording.starts.clear();
	recording.firstCall = 0;
	recording.stallEnd = 0;
	recording.waiting = 0;
	recording.stalled = false;

	BMediaRoster* roster = BMediaRoster::Roster();
	media_output output;
	int32 count = 0;
	status_t status = roster->GetFreeOutputsFor(node, &output, 1, &count,
		B_MEDIA_RAW_AUDIO);
	if (status == B_OK && count < 1)
		status = B_BUSY;
	if (status != B_OK)
		return status;

	BMediaRecorder recorder("record pool test", B_MEDIA_RAW_AUDIO);
	status = recorder.InitCheck();
	if (status != B_OK)
		return status;
	recorder.SetHooks(record_buffer, NULL, &recording);
	format = output.format;
	status = recorder.Connect(node, &output, &format);
	if (status != B_OK)
		return status;
	status = recorder.Start();
	if (status == B_OK) {
		snooze(1500000);
		recorder.Stop();
	}
	format = recorder.AcceptedFormat();
	recorder.Disconnect();
	return status;
}


int
main()
{
	BApplication app("application/x-vnd.Renga-media-record-pool-test");
	printf("CE-SUITE " SUITE " START\n");
	fflush(stdout);

	BMediaRoster* roster = BMediaRoster::Roster();
	Recording recording;
	media_format format;
	status_t status = B_ENTRY_NOT_FOUND;
	BString used;
	media_node usedNode;
	bool haveNode = false;
	// The nodes are still coming up just after media_server starts: up to
	// three rounds over the inputs.
	for (int round = 0; round < 3 && recording.starts.size() <= 10;
			round++) {
		if (round > 0)
			snooze(2000000);
		dormant_node_info infos[16];
		int32 count = 16;
		if (roster->GetDormantNodes(infos, &count, NULL, NULL, NULL,
				B_BUFFER_PRODUCER | B_PHYSICAL_INPUT, 0) != B_OK) {
			count = 0;
		}
		for (int32 i = 0; i < count && recording.starts.size() <= 10; i++) {
			if (strcmp(infos[i].name, RENGA_LOOPBACK_FLAVOR_NAME) == 0)
				continue;
			media_node node;
			media_node_id ids[4];
			int32 instances = 4;
			if (roster->GetInstancesFor(infos[i].addon, infos[i].flavor_id,
					ids, &instances) == B_OK && instances > 0) {
				status = roster->GetNodeFor(ids[0], &node);
			} else {
				status = roster->InstantiateDormantNode(infos[i], &node,
					B_FLAVOR_IS_GLOBAL);
			}
			if (status != B_OK)
				continue;
			status = record_once(node, recording, format);
			used = infos[i].name;
			if (status == B_OK && recording.starts.size() > 10) {
				usedNode = node;
				haveNode = true;
			} else
				roster->ReleaseNode(node);
		}
	}
	report("recorded", status == B_OK && recording.starts.size() > 10,
		"%s, %d buffers from \"%s\"", strerror(status),
		(int)recording.starts.size(), used.String());

	const media_raw_audio_format& raw = format.u.raw_audio;
	size_t sampleSize = raw.format & media_raw_audio_format::B_AUDIO_SIZE_MASK;
	double frames = sampleSize > 0 && raw.channel_count > 0
		? (double)raw.buffer_size / sampleSize / raw.channel_count : 0;
	bigtime_t duration = raw.frame_rate > 0
		? (bigtime_t)(frames * 1000000 / raw.frame_rate) : 0;

	// The buffers recorded during the stall have to wait for the hook, all of
	// them: one that finds no free buffer in the pool is lost. (Their start
	// times cannot show it: in QEMU they shift by more than a period without
	// any stall.) The host can hold up the emulated card during the stall, so
	// that fewer are recorded; three tries. A pool that is too small holds
	// too few in every one.
	int32 expected = duration > 0 ? (int32)(kStall / duration) - 1 : 0;
	int32 best = recording.waiting;
	int tries = 1;
	for (; tries < 3 && best < expected && status == B_OK; tries++) {
		if (record_once(usedNode, recording, format) != B_OK)
			break;
		best = std::max(best, recording.waiting);
	}
	report("stall_loses_nothing", duration > 0 && recording.stalled
			&& best >= expected,
		"the hook stalled %s for %d ms; %d buffers of %.1f ms had waited "
		"(want at least %d), %d tries", recording.stalled ? "once" : "never",
		(int)(kStall / 1000), (int)best, duration / 1000.0, (int)expected,
		tries);
	if (haveNode)
		roster->ReleaseNode(usedNode);

	printf("CE-SUITE " SUITE " DONE failures=%d\n", sFailures);
	fflush(stdout);
	return sFailures == 0 ? 0 : 1;
}
